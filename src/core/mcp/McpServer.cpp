#include "core/mcp/McpServer.h"

#include "core/AppInfo.h"
#include "core/model/Workspace.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimer>

#include <memory>

namespace thunderhead::core {

namespace {

constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;
constexpr int kRequestCancelled = -32800;

const char* const kLatestVersion = "2025-06-18";
const char* const kOldestVersion = "2024-11-05";

QJsonObject reply(const QJsonValue& id, const QJsonObject& result)
{
    return { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") }, { QStringLiteral("id"), id },
        { QStringLiteral("result"), result } };
}

QJsonObject errorReply(const QJsonValue& id, int code, const QString& message)
{
    return { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") }, { QStringLiteral("id"), id },
        { QStringLiteral("error"),
            QJsonObject {
                { QStringLiteral("code"), code }, { QStringLiteral("message"), message } } } };
}

QString idKey(const QJsonValue& id)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray { id }).toJson(QJsonDocument::Compact));
}

HttpResponse jsonResponse(int status, const QJsonValue& value)
{
    HttpResponse r;
    r.status = status;
    r.body = value.isArray() ? QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact)
                             : QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact);
    return r;
}

QString randomToken()
{
    QByteArray bytes(32, Qt::Uninitialized);
    QRandomGenerator* rng = QRandomGenerator::system();
    for (char& b : bytes)
        b = static_cast<char>(rng->bounded(256));
    return QString::fromLatin1(bytes.toHex());
}

} // namespace

bool McpClient::isThunderhead() const
{
    return agentId == Workspace::thunderheadRoomId();
}

// ------------------------------------------------------------------ Call

McpCall::McpCall(
    const McpClient& client, const QString& tool, const QJsonObject& arguments, QObject* parent)
    : QObject(parent)
    , m_client(client)
    , m_tool(tool)
    , m_arguments(arguments)
{
}

void McpCall::finish(const QString& text, bool isError)
{
    if (m_finished)
        return;
    m_finished = true;
    emit finished(text, isError);
    deleteLater();
}

void McpCall::cancel()
{
    if (m_finished)
        return;
    m_finished = true;
    emit cancelled();
    deleteLater();
}

// ------------------------------------------------------------------ Server

struct McpServer::Batch {
    QPointer<HttpExchange> exchange; // null for in-process use
    bool isArray = false;
    QList<QJsonObject> replies;
    QList<bool> filled;
    QList<QPointer<McpCall>> calls;
    bool building = true; // still reading the request's messages
    bool responded = false;
};

McpServer::McpServer(QObject* parent)
    : QObject(parent)
{
    m_http.setHandler([this](HttpExchange* exchange) { onRequest(exchange); });
}

McpServer::~McpServer()
{
    stop();
}

bool McpServer::start(QString* error)
{
    if (m_http.isListening())
        return true;
    if (!m_http.listen(0)) {
        if (error)
            *error = tr("The local MCP server could not start.");
        return false;
    }
    return true;
}

void McpServer::stop()
{
    const QStringList tokens = m_clients.keys();
    for (const QString& token : tokens)
        revokeToken(token);
    m_http.close();
}

QString McpServer::url() const
{
    return QStringLiteral("http://127.0.0.1:%1%2").arg(port()).arg(QLatin1String(kPath));
}

QString McpServer::issueToken(const QString& agentId)
{
    McpClient client;
    client.token = randomToken();
    client.agentId = agentId;
    m_clients.insert(client.token, client);
    return client.token;
}

void McpServer::revokeToken(const QString& token)
{
    const QHash<QString, QPointer<McpCall>> calls = m_inFlight.take(token);
    for (const QPointer<McpCall>& call : calls) {
        if (call)
            call->cancel();
    }
    m_clients.remove(token);
}

const McpClient* McpServer::client(const QString& token) const
{
    auto it = m_clients.constFind(token);
    return it == m_clients.cend() ? nullptr : &it.value();
}

QByteArray McpServer::clientConfig(const QString& token) const
{
    const QJsonObject server {
        { QStringLiteral("type"), QStringLiteral("http") },
        { QStringLiteral("url"), url() },
        { QStringLiteral("headers"),
            QJsonObject {
                { QStringLiteral("Authorization"), QStringLiteral("Bearer ") + token } } },
    };
    return QJsonDocument(QJsonObject { { QStringLiteral("mcpServers"),
                             QJsonObject { { QString::fromLatin1(kServerName), server } } } })
        .toJson(QJsonDocument::Indented);
}

QString McpServer::qualifiedName(const QString& tool)
{
    return QStringLiteral("mcp__%1__%2").arg(QLatin1String(kServerName), tool);
}

void McpServer::addTool(const McpTool& tool)
{
    for (McpTool& existing : m_tools) {
        if (existing.name == tool.name) {
            existing = tool;
            return;
        }
    }
    m_tools << tool;
}

QList<McpTool> McpServer::toolsFor(const McpClient& client) const
{
    const int bit = client.isThunderhead() ? static_cast<int>(McpAudience::Thunderhead)
                                           : static_cast<int>(McpAudience::Worker);
    QList<McpTool> visible;
    for (const McpTool& tool : m_tools) {
        if (static_cast<int>(tool.audience) & bit)
            visible << tool;
    }
    return visible;
}

bool McpServer::hasTool(const QString& name) const
{
    for (const McpTool& tool : m_tools) {
        if (tool.name == name)
            return true;
    }
    return false;
}

QString McpServer::negotiateVersion(const QString& requested)
{
    // Only tools with text results are offered, which every dated version
    // of the protocol since the first supports in the same way.
    static const QRegularExpression dated(QStringLiteral("^\\d{4}-\\d{2}-\\d{2}$"));
    if (dated.match(requested).hasMatch() && requested >= QLatin1String(kOldestVersion))
        return requested;
    return QString::fromLatin1(kLatestVersion);
}

McpCall* McpServer::call(const McpClient& client, const QString& tool, const QJsonObject& arguments)
{
    for (const McpTool& t : toolsFor(client)) {
        if (t.name != tool)
            continue;
        auto* c = new McpCall(client, tool, arguments, this);
        auto handler = t.handler;
        emit toolCalled(client.agentId, tool);
        QTimer::singleShot(0, c, [c, handler] {
            if (c->isFinished())
                return; // cancelled before it started
            if (handler)
                handler(c);
            else
                c->fail(QStringLiteral("This tool is not available."));
        });
        return c;
    }
    return nullptr;
}

bool McpServer::hostAllowed(const HttpRequest& request) const
{
    const QString host = QString::fromLatin1(request.header("host")).toLower();
    const QString port = QString::number(this->port());
    const QStringList allowed
        = { QStringLiteral("127.0.0.1:") + port, QStringLiteral("localhost:") + port };
    if (!allowed.contains(host))
        return false;
    const QByteArray origin = request.header("origin");
    if (origin.isEmpty())
        return true;
    const QString o = QString::fromLatin1(origin).toLower();
    return o == QStringLiteral("http://") + allowed.at(0)
        || o == QStringLiteral("http://") + allowed.at(1);
}

void McpServer::onRequest(HttpExchange* exchange)
{
    const HttpRequest& request = exchange->request();
    if (request.path != kPath && request.path != QByteArray(kPath) + '/') {
        exchange->respond({ 404, "text/plain", "Not Found" });
        return;
    }
    if (!hostAllowed(request)) {
        exchange->respond({ 403, "text/plain", "Forbidden" });
        return;
    }
    if (request.method != "POST") {
        // No server-to-client stream (GET) and no sessions to end (DELETE).
        HttpResponse r { 405, "text/plain", "Method Not Allowed" };
        r.extraHeaders << std::pair<QByteArray, QByteArray>("Allow", "POST");
        exchange->respond(r);
        return;
    }
    const QByteArray auth = request.header("authorization");
    const McpClient* found
        = auth.startsWith("Bearer ") ? client(QString::fromLatin1(auth.mid(7).trimmed())) : nullptr;
    if (!found) {
        exchange->respond({ 401, "application/json", R"({"error":"unauthorized"})" });
        return;
    }
    const McpClient caller = *found;

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(request.body, &parseError);
    if (parseError.error != QJsonParseError::NoError || (!doc.isObject() && !doc.isArray())) {
        exchange->respond(
            jsonResponse(400, errorReply(QJsonValue::Null, kParseError, tr("Parse error"))));
        return;
    }
    QJsonArray messages;
    auto batch = std::make_shared<Batch>();
    batch->exchange = exchange;
    if (doc.isArray()) {
        batch->isArray = true;
        messages = doc.array();
        if (messages.isEmpty()) {
            exchange->respond(jsonResponse(
                400, errorReply(QJsonValue::Null, kInvalidRequest, tr("Empty batch"))));
            return;
        }
    } else {
        messages.append(doc.object());
    }

    // A disconnect cancels whatever this request started.
    connect(exchange, &HttpExchange::closed, this, [batch] {
        batch->responded = true;
        for (const QPointer<McpCall>& call : std::as_const(batch->calls)) {
            if (call)
                call->cancel();
        }
    });

    for (const QJsonValue& value : std::as_const(messages)) {
        const qsizetype slot = batch->replies.size();
        batch->replies.append(QJsonObject());
        batch->filled.append(false);
        if (!value.isObject()) {
            completeSlot(
                batch, slot, errorReply(QJsonValue::Null, kInvalidRequest, tr("Invalid request")));
            continue;
        }
        if (!handleMessage(caller, value.toObject(), batch, slot)) {
            // A notification or a response: nothing to send back for it.
            batch->replies.removeAt(slot);
            batch->filled.removeAt(slot);
        }
    }
    batch->building = false;
    if (batch->replies.isEmpty()) {
        batch->responded = true;
        exchange->respond({ 202, QByteArray(), QByteArray() });
        return;
    }
    respondIfComplete(batch);
}

bool McpServer::handleMessage(const McpClient& client, const QJsonObject& message,
    const std::shared_ptr<Batch>& batch, qsizetype slot)
{
    const QString method = message.value(QStringLiteral("method")).toString();
    if (method.isEmpty())
        return false; // a response to something we never send
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();
    if (!message.contains(QStringLiteral("id"))) {
        if (method == QLatin1String("notifications/cancelled")) {
            const QString key = idKey(params.value(QStringLiteral("requestId")));
            if (QPointer<McpCall> call = m_inFlight.value(client.token).value(key))
                call->cancel();
        }
        return false;
    }
    const QJsonValue id = message.value(QStringLiteral("id"));

    if (method == QLatin1String("initialize")) {
        const QString version
            = negotiateVersion(params.value(QStringLiteral("protocolVersion")).toString());
        const QString instructions = client.isThunderhead()
            ? tr("Tools for managing the Thunderhead Agent Manager workspace.")
            : tr("Tools for messaging other rooms and the Thunderhead.");
        completeSlot(batch, slot,
            reply(id,
                {
                    { QStringLiteral("protocolVersion"), version },
                    { QStringLiteral("capabilities"),
                        QJsonObject { { QStringLiteral("tools"),
                            QJsonObject { { QStringLiteral("listChanged"), false } } } } },
                    { QStringLiteral("serverInfo"),
                        QJsonObject { { QStringLiteral("name"), QString::fromLatin1(kServerName) },
                            { QStringLiteral("title"), AppInfo::name() },
                            { QStringLiteral("version"), AppInfo::versionString() } } },
                    { QStringLiteral("instructions"), instructions },
                }));
        return true;
    }
    if (method == QLatin1String("ping")) {
        completeSlot(batch, slot, reply(id, {}));
        return true;
    }
    if (method == QLatin1String("tools/list")) {
        QJsonArray tools;
        for (const McpTool& tool : toolsFor(client)) {
            tools.append(QJsonObject { { QStringLiteral("name"), tool.name },
                { QStringLiteral("description"), tool.description },
                { QStringLiteral("inputSchema"), tool.inputSchema } });
        }
        completeSlot(batch, slot, reply(id, { { QStringLiteral("tools"), tools } }));
        return true;
    }
    if (method == QLatin1String("tools/call")) {
        const QString name = params.value(QStringLiteral("name")).toString();
        const QJsonValue args = params.value(QStringLiteral("arguments"));
        if (!args.isUndefined() && !args.isNull() && !args.isObject()) {
            completeSlot(
                batch, slot, errorReply(id, kInvalidParams, tr("Arguments must be an object.")));
            return true;
        }
        McpCall* call = this->call(client, name, args.toObject());
        if (!call) {
            completeSlot(
                batch, slot, errorReply(id, kInvalidParams, tr("Unknown tool: %1").arg(name)));
            return true;
        }
        const QString key = idKey(id);
        m_inFlight[client.token].insert(key, call);
        batch->calls << call;
        const QString token = client.token;
        auto forget = [this, token, key] {
            auto it = m_inFlight.find(token);
            if (it != m_inFlight.end()) {
                it->remove(key);
                if (it->isEmpty())
                    m_inFlight.erase(it);
            }
        };
        connect(call, &McpCall::finished, this,
            [this, batch, slot, id, forget](const QString& text, bool isError) {
                forget();
                completeSlot(batch, slot,
                    reply(id,
                        { { QStringLiteral("content"),
                              QJsonArray {
                                  QJsonObject { { QStringLiteral("type"), QStringLiteral("text") },
                                      { QStringLiteral("text"), text } } } },
                            { QStringLiteral("isError"), isError } }));
            });
        connect(call, &McpCall::cancelled, this, [this, batch, slot, id, forget] {
            forget();
            completeSlot(batch, slot, errorReply(id, kRequestCancelled, tr("Request cancelled")));
        });
        return true;
    }
    completeSlot(
        batch, slot, errorReply(id, kMethodNotFound, tr("Method not found: %1").arg(method)));
    return true;
}

void McpServer::completeSlot(
    const std::shared_ptr<Batch>& batch, qsizetype slot, const QJsonObject& answer)
{
    if (slot < 0 || slot >= batch->replies.size() || batch->filled.at(slot))
        return;
    batch->replies[slot] = answer;
    batch->filled[slot] = true;
    respondIfComplete(batch);
}

void McpServer::respondIfComplete(const std::shared_ptr<Batch>& batch)
{
    if (batch->building || batch->responded || batch->filled.contains(false))
        return;
    batch->responded = true;
    if (!batch->exchange)
        return; // the client is gone
    if (batch->isArray) {
        QJsonArray all;
        for (const QJsonObject& r : std::as_const(batch->replies))
            all.append(r);
        batch->exchange->respond(jsonResponse(200, all));
    } else {
        batch->exchange->respond(jsonResponse(200, batch->replies.first()));
    }
}

} // namespace thunderhead::core
