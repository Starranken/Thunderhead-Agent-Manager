// A stand-in for the Claude Code CLI in tests.
//
// As a worker (task on stdin, then end of input) it prints scripted
// stream-json, chosen by FAKE_CLAUDE_MODE:
//   complete (default), blocked, noresult (fails like a signed-out CLI),
//   permission: asks the app's MCP "approve" tool whether it may run
//     FAKE_CLAUDE_COMMAND (default "pytest -q"), and finishes accordingly,
//   ask: calls ask_thunderhead, then completes.
//
// As the Thunderhead (--input-format stream-json) it reads one user message
// per line and answers each from FAKE_CLAUDE_SCRIPT, a JSON file:
//   { "turns": [ { "calls": [ { "tool": "create_task", "args": {...},
//                               "save": "task" } ],
//                  "text": "..." } ] }
// Calls go to the real MCP server named in --mcp-config, over HTTP. A
// string argument "$name" is replaced with the "id" of an earlier result
// saved as "name". With FAKE_CLAUDE_NO_RESUME set, --resume fails the way a
// missing conversation does.
//
// If FAKE_CLAUDE_RECORD names a file, it writes what it was given there
// (as a worker), or appends one JSON line per turn (as the Thunderhead).

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

#include <cstdio>
#include <iostream>
#include <string>

namespace {

void emitEvent(const QJsonObject& event)
{
    const QByteArray line = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stdout);
    std::fflush(stdout);
}

QJsonObject assistant(const QJsonArray& content)
{
    return { { QStringLiteral("type"), QStringLiteral("assistant") },
        { QStringLiteral("message"),
            QJsonObject { { QStringLiteral("role"), QStringLiteral("assistant") },
                { QStringLiteral("content"), content } } } };
}

QJsonObject textBlock(const QString& text)
{
    return { { QStringLiteral("type"), QStringLiteral("text") }, { QStringLiteral("text"), text } };
}

QString argAfter(const QStringList& args, const QString& flag)
{
    const qsizetype i = args.indexOf(flag);
    return i >= 0 && i + 1 < args.size() ? args.at(i + 1) : QString();
}

// A minimal MCP client over Streamable HTTP, blocking.
class Mcp {
public:
    explicit Mcp(const QString& configPath)
    {
        QFile file(configPath);
        if (!file.open(QIODevice::ReadOnly))
            return;
        const QJsonObject server = QJsonDocument::fromJson(file.readAll())
                                       .object()
                                       .value(QStringLiteral("mcpServers"))
                                       .toObject()
                                       .value(QStringLiteral("thunderhead"))
                                       .toObject();
        m_url = QUrl(server.value(QStringLiteral("url")).toString());
        m_net.setProxy(QNetworkProxy::NoProxy);
        m_auth = server.value(QStringLiteral("headers"))
                     .toObject()
                     .value(QStringLiteral("Authorization"))
                     .toString()
                     .toUtf8();
    }
    bool isValid() const { return m_url.isValid() && !m_auth.isEmpty(); }

    QJsonObject request(const QString& method, const QJsonObject& params)
    {
        QNetworkRequest req(m_url);
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        req.setRawHeader("Accept", "application/json, text/event-stream");
        req.setRawHeader("Authorization", m_auth);
        const QJsonObject body { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
            { QStringLiteral("id"), ++m_id }, { QStringLiteral("method"), method },
            { QStringLiteral("params"), params } };
        QNetworkReply* reply = m_net.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();
        const QJsonObject result = QJsonDocument::fromJson(reply->readAll()).object();
        reply->deleteLater();
        return result;
    }

    void initialize()
    {
        request(QStringLiteral("initialize"),
            { { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") },
                { QStringLiteral("capabilities"), QJsonObject() },
                { QStringLiteral("clientInfo"),
                    QJsonObject { { QStringLiteral("name"), QStringLiteral("fake-claude") },
                        { QStringLiteral("version"), QStringLiteral("1") } } } });
    }

    // Returns the text of the result; *isError for tool errors.
    QString call(const QString& tool, const QJsonObject& args, bool* isError)
    {
        const QJsonObject response = request(QStringLiteral("tools/call"),
            { { QStringLiteral("name"), tool }, { QStringLiteral("arguments"), args } });
        if (response.contains(QStringLiteral("error"))) {
            *isError = true;
            return response.value(QStringLiteral("error"))
                .toObject()
                .value(QStringLiteral("message"))
                .toString();
        }
        const QJsonObject result = response.value(QStringLiteral("result")).toObject();
        *isError = result.value(QStringLiteral("isError")).toBool();
        return result.value(QStringLiteral("content"))
            .toArray()
            .first()
            .toObject()
            .value(QStringLiteral("text"))
            .toString();
    }

private:
    QNetworkAccessManager m_net;
    QUrl m_url;
    QByteArray m_auth;
    int m_id = 0;
};

QJsonValue substitute(const QJsonValue& value, const QHash<QString, QString>& vars)
{
    if (value.isString() && value.toString().startsWith(QLatin1Char('$')))
        return vars.value(value.toString().mid(1), value.toString());
    if (value.isObject()) {
        QJsonObject o = value.toObject();
        for (auto it = o.begin(); it != o.end(); ++it)
            it.value() = substitute(it.value(), vars);
        return o;
    }
    return value;
}

void emitResult(const QString& text, double cost = 0.01)
{
    emitEvent({ { QStringLiteral("type"), QStringLiteral("result") },
        { QStringLiteral("subtype"), QStringLiteral("success") },
        { QStringLiteral("is_error"), false }, { QStringLiteral("result"), text },
        { QStringLiteral("num_turns"), 2 }, { QStringLiteral("total_cost_usd"), cost },
        { QStringLiteral("usage"),
            QJsonObject { { QStringLiteral("input_tokens"), 500 },
                { QStringLiteral("output_tokens"), 100 } } } });
}

int runThunderhead(const QStringList& args)
{
    const QString resume = argAfter(args, QStringLiteral("--resume"));
    if (!resume.isEmpty() && qEnvironmentVariableIsSet("FAKE_CLAUDE_NO_RESUME")) {
        std::fputs("No conversation found with session ID: ", stderr);
        std::fputs(resume.toUtf8().constData(), stderr);
        std::fputs("\n", stderr);
        return 1;
    }
    const QString sessionId
        = resume.isEmpty() ? argAfter(args, QStringLiteral("--session-id")) : resume;
    QJsonArray turns;
    if (QFile script(qEnvironmentVariable("FAKE_CLAUDE_SCRIPT")); script.open(QIODevice::ReadOnly))
        turns = QJsonDocument::fromJson(script.readAll())
                    .object()
                    .value(QStringLiteral("turns"))
                    .toArray();
    Mcp mcp(argAfter(args, QStringLiteral("--mcp-config")));
    if (mcp.isValid())
        mcp.initialize();
    QHash<QString, QString> vars;
    const QString record = qEnvironmentVariable("FAKE_CLAUDE_RECORD");

    std::string line;
    int turn = 0;
    bool first = true;
    while (std::getline(std::cin, line)) {
        const QJsonObject message
            = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        if (message.value(QStringLiteral("type")).toString() != QLatin1String("user"))
            continue;
        const QString text = message.value(QStringLiteral("message"))
                                 .toObject()
                                 .value(QStringLiteral("content"))
                                 .toString();
        if (!record.isEmpty()) {
            QFile out(record);
            out.open(QIODevice::Append);
            out.write(QJsonDocument(QJsonObject { { QStringLiteral("args"),
                                                      QJsonArray::fromStringList(args) },
                                        { QStringLiteral("turn"), text },
                                        { QStringLiteral("cwd"), QDir::currentPath() } })
                          .toJson(QJsonDocument::Compact)
                + '\n');
        }
        if (first) {
            emitEvent({ { QStringLiteral("type"), QStringLiteral("system") },
                { QStringLiteral("subtype"), QStringLiteral("init") },
                { QStringLiteral("session_id"), sessionId } });
            first = false;
        }
        const QJsonObject script = turns.at(turn++).toObject();
        for (const QJsonValue& v : script.value(QStringLiteral("calls")).toArray()) {
            const QJsonObject call = v.toObject();
            const QString tool = call.value(QStringLiteral("tool")).toString();
            const QJsonObject callArgs
                = substitute(call.value(QStringLiteral("args")), vars).toObject();
            emitEvent(
                assistant({ QJsonObject { { QStringLiteral("type"), QStringLiteral("tool_use") },
                    { QStringLiteral("name"), QStringLiteral("mcp__thunderhead__") + tool },
                    { QStringLiteral("input"), callArgs } } }));
            bool isError = false;
            const QString result = mcp.call(tool, callArgs, &isError);
            if (const QString save = call.value(QStringLiteral("save")).toString(); !save.isEmpty())
                vars.insert(save,
                    QJsonDocument::fromJson(result.toUtf8())
                        .object()
                        .value(QStringLiteral("id"))
                        .toString());
            emitEvent({ { QStringLiteral("type"), QStringLiteral("user") },
                { QStringLiteral("message"),
                    QJsonObject { { QStringLiteral("content"),
                        QJsonArray {
                            QJsonObject { { QStringLiteral("type"), QStringLiteral("tool_result") },
                                { QStringLiteral("is_error"), isError },
                                { QStringLiteral("content"), result } } } } } } });
        }
        const QString reply = script.value(QStringLiteral("text")).toString(QStringLiteral("OK."));
        emitEvent(assistant({ textBlock(reply) }));
        emitResult(reply);
    }
    return 0;
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments().mid(1);
    if (args.contains(QStringLiteral("--input-format")))
        return runThunderhead(args);

    QFile in;
    in.open(stdin, QIODevice::ReadOnly);
    const QString task = QString::fromUtf8(in.readAll());
    const QString mode = qEnvironmentVariable("FAKE_CLAUDE_MODE", QStringLiteral("complete"));

    if (const QString record = qEnvironmentVariable("FAKE_CLAUDE_RECORD"); !record.isEmpty()) {
        QFile out(record);
        out.open(QIODevice::WriteOnly);
        QJsonObject recorded {
            { QStringLiteral("args"), QJsonArray::fromStringList(args) },
            { QStringLiteral("stdin"), task },
            { QStringLiteral("cwd"), QDir::currentPath() },
            { QStringLiteral("hasApiKey"), qEnvironmentVariableIsSet("ANTHROPIC_API_KEY") },
        };
        // The MCP config's token must stay private: record only whether it was there.
        if (QFile config(argAfter(args, QStringLiteral("--mcp-config")));
            config.open(QIODevice::ReadOnly))
            recorded.insert(
                QStringLiteral("mcpConfigHasToken"), config.readAll().contains("Bearer "));
        out.write(QJsonDocument(recorded).toJson());
    }

    if (mode == QLatin1String("noresult")) {
        std::fputs("Invalid API key · Please run /login\n", stderr);
        return 1;
    }

    emitEvent({ { QStringLiteral("type"), QStringLiteral("system") },
        { QStringLiteral("subtype"), QStringLiteral("init") },
        { QStringLiteral("session_id"), QStringLiteral("fake-session") } });

    if (mode == QLatin1String("permission") || mode == QLatin1String("ask")) {
        Mcp mcp(argAfter(args, QStringLiteral("--mcp-config")));
        if (!mcp.isValid()) {
            emitEvent(assistant({ textBlock(QStringLiteral("TASK BLOCKED: no MCP server")) }));
            emitResult(QStringLiteral("TASK BLOCKED: no MCP server"));
            return 0;
        }
        mcp.initialize();
        bool isError = false;
        QString finalText;
        if (mode == QLatin1String("ask")) {
            const QString answer = mcp.call(QStringLiteral("ask_thunderhead"),
                { { QStringLiteral("question"), QStringLiteral("Which Python version?") } },
                &isError);
            finalText = isError ? QStringLiteral("TASK BLOCKED: ") + answer
                                : QStringLiteral("Done.\nTASK COMPLETE: Asked the Thunderhead.");
        } else {
            const QString command
                = qEnvironmentVariable("FAKE_CLAUDE_COMMAND", QStringLiteral("pytest -q"));
            const QString answer = mcp.call(QStringLiteral("approve"),
                { { QStringLiteral("tool_name"), QStringLiteral("Bash") },
                    { QStringLiteral("input"),
                        QJsonObject { { QStringLiteral("command"), command } } },
                    { QStringLiteral("tool_use_id"), QStringLiteral("toolu_1") } },
                &isError);
            const QJsonObject decision = QJsonDocument::fromJson(answer.toUtf8()).object();
            if (decision.value(QStringLiteral("behavior")).toString() == QLatin1String("allow"))
                finalText = QStringLiteral("Ran it.\nTASK COMPLETE: Ran %1.").arg(command);
            else
                finalText = QStringLiteral("TASK BLOCKED: %1")
                                .arg(decision.value(QStringLiteral("message")).toString());
        }
        emitEvent(assistant({ textBlock(finalText) }));
        emitResult(finalText);
        return 0;
    }

    emitEvent(assistant({ textBlock(QStringLiteral("I'll write the script.")) }));
    emitEvent(assistant({ QJsonObject { { QStringLiteral("type"), QStringLiteral("tool_use") },
        { QStringLiteral("name"), QStringLiteral("Write") },
        { QStringLiteral("input"),
            QJsonObject { { QStringLiteral("file_path"), QStringLiteral("main.py") } } } } }));
    emitEvent({ { QStringLiteral("type"), QStringLiteral("user") },
        { QStringLiteral("message"),
            QJsonObject { { QStringLiteral("content"),
                QJsonArray { QJsonObject {
                    { QStringLiteral("type"), QStringLiteral("tool_result") },
                    { QStringLiteral("is_error"), true },
                    { QStringLiteral("content"),
                        QStringLiteral("Permission to use Bash has been denied.") } } } } } } });

    const bool blocked = mode == QLatin1String("blocked");
    const QString finalText = blocked
        ? QStringLiteral("I could not run the tests.\nTASK BLOCKED: pytest is not allowed")
        : QStringLiteral("Done.\nTASK COMPLETE: Wrote main.py with a CLI.");
    emitEvent(assistant({ textBlock(finalText) }));
    emitEvent({ { QStringLiteral("type"), QStringLiteral("result") },
        { QStringLiteral("subtype"), QStringLiteral("success") },
        { QStringLiteral("is_error"), false }, { QStringLiteral("result"), finalText },
        { QStringLiteral("num_turns"), 3 }, { QStringLiteral("total_cost_usd"), 0.0123 },
        { QStringLiteral("usage"),
            QJsonObject { { QStringLiteral("input_tokens"), 1200 },
                { QStringLiteral("cache_read_input_tokens"), 300 },
                { QStringLiteral("output_tokens"), 450 } } } });
    return 0;
}
