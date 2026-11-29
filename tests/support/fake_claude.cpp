// A stand-in for the Claude Code CLI in tests. It reads the task from stdin
// and prints scripted stream-json, chosen by FAKE_CLAUDE_MODE:
//   complete (default), blocked, noresult (fails like a signed-out CLI).
// If FAKE_CLAUDE_RECORD names a file, it writes what it was given there.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <cstdio>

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

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QFile in;
    in.open(stdin, QIODevice::ReadOnly);
    const QString task = QString::fromUtf8(in.readAll());
    const QString mode = qEnvironmentVariable("FAKE_CLAUDE_MODE", QStringLiteral("complete"));

    if (const QString record = qEnvironmentVariable("FAKE_CLAUDE_RECORD"); !record.isEmpty()) {
        QFile out(record);
        out.open(QIODevice::WriteOnly);
        out.write(QJsonDocument(
            QJsonObject {
                { QStringLiteral("args"), QJsonArray::fromStringList(app.arguments().mid(1)) },
                { QStringLiteral("stdin"), task },
                { QStringLiteral("cwd"), QDir::currentPath() },
                { QStringLiteral("hasApiKey"), qEnvironmentVariableIsSet("ANTHROPIC_API_KEY") },
            })
                      .toJson());
    }

    if (mode == QLatin1String("noresult")) {
        std::fputs("Invalid API key · Please run /login\n", stderr);
        return 1;
    }

    emitEvent({ { QStringLiteral("type"), QStringLiteral("system") },
        { QStringLiteral("subtype"), QStringLiteral("init") },
        { QStringLiteral("session_id"), QStringLiteral("fake-session") } });
    emitEvent(assistant({ QJsonObject { { QStringLiteral("type"), QStringLiteral("text") },
        { QStringLiteral("text"), QStringLiteral("I'll write the script.") } } }));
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
    emitEvent(assistant({ QJsonObject { { QStringLiteral("type"), QStringLiteral("text") },
        { QStringLiteral("text"), finalText } } }));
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
