#include "core/providers/OpenAICompatibleProvider.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QUrl>

#include <map>
#include <utility>

namespace thunderhead::core {

namespace {

QString roleName(ChatMessage::Role role)
{
    switch (role) {
    case ChatMessage::Role::System:
        return QStringLiteral("system");
    case ChatMessage::Role::User:
        return QStringLiteral("user");
    case ChatMessage::Role::Assistant:
        return QStringLiteral("assistant");
    case ChatMessage::Role::Tool:
        return QStringLiteral("tool");
    }
    return QStringLiteral("user");
}

// The server's own error message, if the body has one.
QString errorFromBody(const QByteArray& body)
{
    const QJsonObject obj = QJsonDocument::fromJson(body).object();
    const QJsonValue error = obj.value(QStringLiteral("error"));
    if (error.isObject())
        return error.toObject().value(QStringLiteral("message")).toString();
    if (error.isString())
        return error.toString();
    return QString::fromUtf8(body.left(300)).trimmed();
}

} // namespace

// ------------------------------------------------------------------ The call

class OpenAIChatCall : public ChatCall {
public:
    OpenAIChatCall(OpenAICompatibleProvider* provider, ChatRequest request)
        : m_provider(provider)
        , m_request(std::move(request))
    {
    }

protected:
    void startRequest() override
    {
        // The API key first (from the keychain, if not in memory yet).
        QPointer<OpenAIChatCall> self(this);
        m_provider->withKey([self](const QString& error) {
            if (!self || self->isDone() || self->m_aborting)
                return;
            if (!error.isEmpty())
                self->failWith(error);
            else
                self->send();
        });
    }

    void send()
    {
        const QJsonObject body
            = OpenAICompatibleProvider::requestBody(m_request, m_provider->config().defaultModel);
        QNetworkRequest req = m_provider->makeRequest(QStringLiteral("chat/completions"));
        req.setRawHeader("Accept", "text/event-stream");
        m_reply
            = m_provider->m_network.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
        connect(m_reply, &QNetworkReply::readyRead, this, &OpenAIChatCall::onReadyRead);
        connect(m_reply, &QNetworkReply::finished, this, &OpenAIChatCall::onFinished);
    }

    void abortRequest() override
    {
        m_aborting = true; // abort() finishes the reply at once; that is not an error
        if (m_reply)
            m_reply->abort();
    }

private:
    static bool isSuccess(QNetworkReply* reply)
    {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        return status >= 200 && status < 300;
    }

    void onReadyRead()
    {
        if (!m_reply)
            return;
        if (!isSuccess(m_reply)) {
            m_errorBody += m_reply->readAll(); // reported when finished
            return;
        }
        m_buffer += m_reply->readAll();
        processLines();
    }

    // Server-sent events: one "data: <json>" per line; blank lines between.
    void processLines()
    {
        qsizetype newline;
        while ((newline = m_buffer.indexOf('\n')) >= 0) {
            const QByteArray line = m_buffer.left(newline).trimmed();
            m_buffer.remove(0, newline + 1);
            if (!line.startsWith("data:"))
                continue; // comments, "event:" lines, keep-alives
            const QByteArray payload = line.mid(5).trimmed();
            if (payload == "[DONE]") {
                m_sawDone = true;
                continue;
            }
            handleChunk(QJsonDocument::fromJson(payload).object());
        }
    }

    void handleChunk(const QJsonObject& chunk)
    {
        if (chunk.isEmpty())
            return;
        if (chunk.contains(QStringLiteral("error"))) {
            m_streamError = errorFromBody(QJsonDocument(chunk).toJson());
            return;
        }
        if (const QString model = chunk.value(QStringLiteral("model")).toString(); !model.isEmpty())
            m_result.model = model;

        const QJsonObject usage = chunk.value(QStringLiteral("usage")).toObject();
        if (!usage.isEmpty()) {
            m_result.usage.inputTokens = usage.value(QStringLiteral("prompt_tokens")).toInteger();
            m_result.usage.outputTokens
                = usage.value(QStringLiteral("completion_tokens")).toInteger();
            m_result.usage.reported = true;
        }

        const QJsonArray choices = chunk.value(QStringLiteral("choices")).toArray();
        if (choices.isEmpty())
            return;
        const QJsonObject choice = choices.first().toObject();
        if (const QString reason = choice.value(QStringLiteral("finish_reason")).toString();
            !reason.isEmpty())
            m_result.finishReason = reason;

        const QJsonObject delta = choice.value(QStringLiteral("delta")).toObject();
        if (const QString text = delta.value(QStringLiteral("content")).toString();
            !text.isEmpty()) {
            m_result.text += text;
            emit textDelta(text);
        }
        // Tool calls arrive in fragments keyed by index: the id and name
        // first, then the arguments a few characters at a time.
        for (const QJsonValue& v : delta.value(QStringLiteral("tool_calls")).toArray()) {
            const QJsonObject part = v.toObject();
            ToolCall& call = m_calls[part.value(QStringLiteral("index"))
                                         .toInt(static_cast<int>(m_calls.size()))];
            if (const QString id = part.value(QStringLiteral("id")).toString(); !id.isEmpty())
                call.id = id;
            const QJsonObject function = part.value(QStringLiteral("function")).toObject();
            if (const QString name = function.value(QStringLiteral("name")).toString();
                !name.isEmpty())
                call.name = name;
            call.argumentsJson += function.value(QStringLiteral("arguments")).toString();
        }
    }

    void onFinished()
    {
        QNetworkReply* reply = m_reply;
        m_reply = nullptr;
        reply->deleteLater();
        if (isDone() || m_aborting)
            return; // cancelled

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError && status == 0) {
            failWith(tr("Cannot reach %1: %2")
                         .arg(m_provider->config().displayName, reply->errorString()));
            return;
        }
        if (status < 200 || status >= 300) {
            m_errorBody += reply->readAll();
            const QString detail = errorFromBody(m_errorBody);
            failWith(tr("%1 answered %2%3")
                         .arg(m_provider->config().displayName)
                         .arg(status)
                         .arg(detail.isEmpty() ? QString() : QStringLiteral(": ") + detail));
            return;
        }
        // Whatever is left, and a final line without a trailing newline.
        m_buffer += reply->readAll();
        m_buffer += '\n';
        processLines();
        if (!m_streamError.isEmpty()) {
            failWith(tr("%1 reported an error: %2")
                         .arg(m_provider->config().displayName, m_streamError));
            return;
        }

        int generated = 0;
        for (auto& [index, call] : m_calls) {
            Q_UNUSED(index);
            if (call.name.isEmpty())
                continue;
            if (call.id.isEmpty()) // some servers omit ids; results must still pair up
                call.id = QStringLiteral("call_%1").arg(++generated);
            m_result.toolCalls << call;
        }
        if (m_result.finishReason.isEmpty())
            m_result.finishReason = m_result.toolCalls.isEmpty() ? QStringLiteral("stop")
                                                                 : QStringLiteral("tool_calls");
        finishWith(m_result);
    }

    OpenAICompatibleProvider* m_provider;
    ChatRequest m_request;
    QPointer<QNetworkReply> m_reply;
    QByteArray m_buffer;
    QByteArray m_errorBody;
    QString m_streamError;
    bool m_sawDone = false;
    bool m_aborting = false;
    std::map<int, ToolCall> m_calls; // ordered by index
    ChatResult m_result;
};

// ------------------------------------------------------------------ Provider

OpenAICompatibleProvider::OpenAICompatibleProvider(const ProviderConfig& config, QObject* parent)
    : ChatProvider(config, parent)
{
}

void OpenAICompatibleProvider::setApiKey(const QString& key)
{
    m_apiKey = key;
    m_keyLoadedAt = QDateTime::currentDateTimeUtc();
}

void OpenAICompatibleProvider::withKey(std::function<void(const QString& error)> then)
{
    const ProviderConfig& c = config();
    if (!c.hasStoredKey) {
        if (c.needsApiKey() && m_apiKey.isEmpty()) {
            then(tr("No API key is saved for %1. Add one in Settings → Providers → Set API Key.")
                     .arg(c.displayName));
            return;
        }
        then({});
        return;
    }
    const bool fresh = m_keyLoadedAt.isValid()
        && m_keyLoadedAt.msecsTo(QDateTime::currentDateTimeUtc()) < kKeyCacheMs;
    if (fresh || !m_keyLoader) {
        then(!fresh && m_apiKey.isEmpty() && c.needsApiKey()
                ? tr("The API key for %1 could not be read.").arg(c.displayName)
                : QString());
        return;
    }
    m_keyWaiters << std::move(then);
    if (m_keyLoading)
        return;
    m_keyLoading = true;
    QPointer<OpenAICompatibleProvider> self(this);
    m_keyLoader([self](bool ok, const QString& key, const QString& error) {
        if (!self)
            return;
        self->m_keyLoading = false;
        if (ok)
            self->setApiKey(key);
        const QString problem = ok
            ? QString()
            : tr("The API key for %1 could not be read from the system keychain: %2")
                  .arg(self->config().displayName, error);
        const auto waiters = std::exchange(self->m_keyWaiters, {});
        for (const auto& w : waiters)
            w(problem);
    });
}

QNetworkRequest OpenAICompatibleProvider::makeRequest(const QString& path) const
{
    QString base = config().baseUrl;
    if (!base.endsWith(QLatin1Char('/')))
        base += QLatin1Char('/');
    QNetworkRequest req(QUrl(base + path));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(kIdleTimeoutMs);
    if (!m_apiKey.isEmpty())
        req.setRawHeader("Authorization", "Bearer " + m_apiKey.toUtf8());
    return req;
}

QJsonObject OpenAICompatibleProvider::requestBody(
    const ChatRequest& request, const QString& fallbackModel)
{
    QJsonArray messages;
    for (const ChatMessage& m : request.messages) {
        QJsonObject msg { { QStringLiteral("role"), roleName(m.role) },
            { QStringLiteral("content"), m.content } };
        if (!m.toolCalls.isEmpty()) {
            QJsonArray calls;
            for (const ToolCall& c : m.toolCalls) {
                calls.append(QJsonObject {
                    { QStringLiteral("id"), c.id },
                    { QStringLiteral("type"), QStringLiteral("function") },
                    { QStringLiteral("function"),
                        QJsonObject { { QStringLiteral("name"), c.name },
                            { QStringLiteral("arguments"), c.argumentsJson } } },
                });
            }
            msg.insert(QStringLiteral("tool_calls"), calls);
        }
        if (m.role == ChatMessage::Role::Tool)
            msg.insert(QStringLiteral("tool_call_id"), m.toolCallId);
        messages.append(msg);
    }

    QString model = request.model.isEmpty() ? fallbackModel : request.model;
    if (model.isEmpty())
        model = QStringLiteral("default"); // servers serving one model ignore the name

    QJsonObject body {
        { QStringLiteral("model"), model },
        { QStringLiteral("messages"), messages },
        { QStringLiteral("stream"), true },
        { QStringLiteral("stream_options"),
            QJsonObject { { QStringLiteral("include_usage"), true } } },
        { QStringLiteral("max_tokens"), request.maxTokens },
    };
    if (!request.tools.isEmpty()) {
        QJsonArray tools;
        for (const ToolSpec& t : request.tools) {
            tools.append(QJsonObject {
                { QStringLiteral("type"), QStringLiteral("function") },
                { QStringLiteral("function"),
                    QJsonObject { { QStringLiteral("name"), t.name },
                        { QStringLiteral("description"), t.description },
                        { QStringLiteral("parameters"), t.parameters } } },
            });
        }
        body.insert(QStringLiteral("tools"), tools);
    }
    return body;
}

ChatCall* OpenAICompatibleProvider::createCall(const ChatRequest& request)
{
    return new OpenAIChatCall(this, request);
}

void OpenAICompatibleProvider::fetchModels(
    int timeoutMs, std::function<void(const ModelsReply& reply)> done)
{
    QPointer<OpenAICompatibleProvider> self(this);
    withKey([self, timeoutMs, done](const QString& keyError) {
        if (!self)
            return;
        if (!keyError.isEmpty()) {
            ModelsReply r;
            r.error = keyError;
            r.keyMissing = true;
            done(r);
            return;
        }
        QNetworkRequest request = self->makeRequest(QStringLiteral("models"));
        request.setTransferTimeout(timeoutMs);
        QNetworkReply* reply = self->m_network.get(request);
        connect(reply, &QNetworkReply::finished, self, [reply, done, self] {
            reply->deleteLater();
            ModelsReply r;
            r.httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            r.networkError = reply->error();
            const QByteArray body = reply->readAll();
            if (r.httpStatus == 0 && r.networkError != QNetworkReply::NoError) {
                r.error = tr("Cannot reach %1: %2")
                              .arg(self->config().displayName, reply->errorString());
            } else if (r.httpStatus < 200 || r.httpStatus >= 300) {
                const QString detail = errorFromBody(body);
                r.error = tr("%1 answered %2%3")
                              .arg(self->config().displayName)
                              .arg(r.httpStatus)
                              .arg(detail.isEmpty() ? QString() : QStringLiteral(": ") + detail);
            } else {
                const QJsonArray data = QJsonDocument::fromJson(body)
                                            .object()
                                            .value(QStringLiteral("data"))
                                            .toArray();
                for (const QJsonValue& v : data)
                    r.models << v.toObject().value(QStringLiteral("id")).toString();
                r.models.removeAll(QString());
            }
            done(r);
        });
    });
}

void OpenAICompatibleProvider::listModels(ModelsCallback done)
{
    fetchModels(kIdleTimeoutMs, [done](const ModelsReply& r) { done(r.models, r.error); });
}

} // namespace thunderhead::core
