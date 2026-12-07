#include "core/runtime/ClaudeCodeRun.h"

#include "core/mcp/McpServer.h"
#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/spending/SpendLedger.h"
#include "core/thunderhead/ManagementTools.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace thunderhead::core {

namespace {

// A one-line description of a Claude Code tool call for the inspector.
QString describeToolUse(const QJsonObject& block)
{
    const QString name = block.value(QStringLiteral("name")).toString();
    const QJsonObject input = block.value(QStringLiteral("input")).toObject();
    for (const char* key : { "command", "file_path", "path", "pattern", "url", "description" }) {
        const QString value = input.value(QLatin1String(key)).toString();
        if (!value.isEmpty())
            return QStringLiteral("%1: %2").arg(name, value.left(140));
    }
    return name;
}

} // namespace

ClaudeCodeRun::ClaudeCodeRun(const RunSetup& setup, const ProviderConfig& provider, QObject* parent)
    : TaskRun(setup, parent)
    , m_provider(provider)
{
}

ClaudeCodeRun::~ClaudeCodeRun()
{
    if (m_mcp && !m_token.isEmpty())
        m_mcp->revokeToken(m_token);
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000);
    }
}

QStringList ClaudeCodeRun::buildArguments(const Agent& agent, const QString& projectDir,
    const QString& model, const QString& promptFile, const QString& mcpConfigFile)
{
    const PermissionProfile& p = agent.permissions;
    QStringList allowed;
    for (const QString& command : p.allowedCommands) {
        allowed << QStringLiteral("Bash(%1)").arg(command)
                << QStringLiteral("Bash(%1 *)").arg(command);
    }
    for (const QString& action : p.gitActions) {
        if (action == QLatin1String("push"))
            continue; // never pre-approved
        allowed << QStringLiteral("Bash(git %1)").arg(action)
                << QStringLiteral("Bash(git %1 *)").arg(action);
    }
    for (const QString& host : p.allowedHosts)
        allowed << QStringLiteral("WebFetch(domain:%1)").arg(host);
    if (!mcpConfigFile.isEmpty()) {
        allowed << McpServer::qualifiedName(QString::fromLatin1(ManagementTools::kSendMessageTool))
                << McpServer::qualifiedName(QString::fromLatin1(ManagementTools::kAskTool));
    }

    // Deny rules win over allow rules in Claude Code.
    QStringList denied = { QStringLiteral("Bash(git push)"), QStringLiteral("Bash(git push *)"),
        QStringLiteral("WebSearch") };
    if (p.allowedHosts.isEmpty())
        denied << QStringLiteral("WebFetch");

    QStringList args {
        QStringLiteral("-p"),
        QStringLiteral("--output-format"),
        QStringLiteral("stream-json"),
        QStringLiteral("--verbose"),
        QStringLiteral("--no-session-persistence"),
        QStringLiteral("--strict-mcp-config"),
    };
    if (!mcpConfigFile.isEmpty()) {
        args << QStringLiteral("--mcp-config") << QDir::toNativeSeparators(mcpConfigFile)
             << QStringLiteral("--permission-prompt-tool")
             << McpServer::qualifiedName(QString::fromLatin1(ManagementTools::kApproveTool));
    }
    args += QStringList {
        QStringLiteral("--permission-mode"),
        QStringLiteral("acceptEdits"),
        QStringLiteral("--append-system-prompt-file"),
        QDir::toNativeSeparators(promptFile),
    };
    if (!allowed.isEmpty())
        args << QStringLiteral("--allowedTools") << allowed.join(QLatin1Char(','));
    args << QStringLiteral("--disallowedTools") << denied.join(QLatin1Char(','));
    for (const QString& path : p.allowedPaths) {
        if (QDir::cleanPath(path) != QDir::cleanPath(projectDir))
            args << QStringLiteral("--add-dir") << QDir::toNativeSeparators(path);
    }
    if (!model.isEmpty())
        args << QStringLiteral("--model") << model;
    return args;
}

bool ClaudeCodeRun::resolveCommand(const QString& command, const QStringList& args,
    QString* program, QStringList* wrapped, QString* error)
{
    const QString wanted = command.isEmpty() ? QStringLiteral("claude") : command;
    QString found
        = QFileInfo(wanted).isAbsolute() ? wanted : QStandardPaths::findExecutable(wanted);
    if (found.isEmpty() || !QFileInfo(found).isFile()) {
        *error = QObject::tr("Claude Code was not found (\"%1\"). Install it, or set its full path "
                             "in Settings → Providers.")
                     .arg(wanted);
        return false;
    }
#ifdef Q_OS_WIN
    const QString suffix = QFileInfo(found).suffix().toLower();
    if (suffix == QLatin1String("cmd") || suffix == QLatin1String("bat")) {
        // npm installs a .cmd launcher, which only cmd.exe can run. cmd.exe
        // re-parses its command line, so refuse anything it would interpret.
        static const QString unsafe = QStringLiteral("\"%!^&|<>");
        for (const QString& a : args + QStringList { found }) {
            for (const QChar c : a) {
                if (unsafe.contains(c)) {
                    *error = QObject::tr(
                        "An argument for Claude Code contains a character that cannot be "
                        "passed safely through cmd.exe. Install Claude Code's native "
                        "version (claude.exe) or remove the character.");
                    return false;
                }
            }
        }
        *program = QStringLiteral("cmd.exe");
        *wrapped = { QStringLiteral("/d"), QStringLiteral("/s"), QStringLiteral("/c"), found };
        *wrapped += args;
        return true;
    }
#endif
    *program = found;
    *wrapped = args;
    return true;
}

QProcessEnvironment ClaudeCodeRun::processEnvironment(BillingKind billing)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (billing == BillingKind::Subscription) {
        // With an API key in the environment Claude Code would bill that key
        // instead of the user's subscription.
        env.remove(QStringLiteral("ANTHROPIC_API_KEY"));
        env.remove(QStringLiteral("ANTHROPIC_AUTH_TOKEN"));
    }
    env.insert(QStringLiteral("MCP_TOOL_TIMEOUT"), QStringLiteral("86400000"));
    for (const QString& name : { QStringLiteral("NO_PROXY"), QStringLiteral("no_proxy") }) {
        QString value = env.value(name);
        for (const QString& host : { QStringLiteral("127.0.0.1"), QStringLiteral("localhost") }) {
            if (!value.split(QLatin1Char(',')).contains(host))
                value += (value.isEmpty() ? QString() : QStringLiteral(",")) + host;
        }
        env.insert(name, value);
    }
    return env;
}

RunOutcome ClaudeCodeRun::outcomeFrom(const QString& finalText, bool isError, QString* summary)
{
    // The last marker line wins.
    const QStringList lines = finalText.split(QLatin1Char('\n'));
    for (qsizetype i = lines.size() - 1; i >= 0; --i) {
        const QString line = lines.at(i).trimmed();
        if (line.startsWith(QLatin1String("TASK COMPLETE:"), Qt::CaseInsensitive)) {
            *summary = line.mid(14).trimmed();
            return RunOutcome::Completed;
        }
        if (line.startsWith(QLatin1String("TASK BLOCKED:"), Qt::CaseInsensitive)) {
            *summary = line.mid(13).trimmed();
            return RunOutcome::Blocked;
        }
    }
    *summary = finalText.trimmed().right(400);
    if (isError)
        return RunOutcome::Failed;
    // Finished without a marker: treat as done, but let the user review.
    return RunOutcome::Completed;
}

void ClaudeCodeRun::start()
{
    const Workspace& ws = *setup().workspace;
    const Agent* agent = ws.agent(agentId());
    const Task* task = ws.task(taskId());
    const Room* room = task ? ws.room(task->roomId) : nullptr;
    if (!agent || !task || !room) {
        end(RunOutcome::Failed, tr("The agent or task is missing."));
        return;
    }
    m_roomId = room->id;
    m_totals.providerId = m_provider.id;
    m_totals.model
        = agent->provider.model.isEmpty() ? m_provider.defaultModel : agent->provider.model;

    // The system prompt goes in a file: it can be long, and command lines
    // (especially through cmd.exe) are a poor place for free text.
    m_promptFile = std::make_unique<QTemporaryFile>(
        QDir::temp().filePath(QStringLiteral("thunderhead-prompt-XXXXXX.txt")));
    if (!m_promptFile->open()) {
        end(RunOutcome::Failed, tr("Cannot write the prompt file."));
        return;
    }
    const bool messaging = setup().mcp && setup().mcp->isRunning();
    m_promptFile->write(
        TaskPrompt::system(ws, setup().workspaceDir, *agent, *room, true, messaging).toUtf8());
    m_promptFile->flush();

    // The app's MCP server, with a token for this run only: Claude Code asks
    // its permission questions there, and sends messages.
    m_mcp = setup().mcp;
    if (m_mcp && m_mcp->isRunning()) {
        m_token = m_mcp->issueToken(agentId());
        m_mcpFile = std::make_unique<QTemporaryFile>(
            QDir::temp().filePath(QStringLiteral("thunderhead-mcp-XXXXXX.json")));
        const QByteArray config = m_mcp->clientConfig(m_token);
        if (!m_mcpFile->open() || m_mcpFile->write(config) != config.size()
            || !m_mcpFile->flush()) {
            end(RunOutcome::Failed, tr("Cannot write the MCP configuration."));
            return;
        }
    }

    const QStringList args = buildArguments(*agent, room->location.path,
        agent->provider.model.isEmpty() ? m_provider.defaultModel : agent->provider.model,
        m_promptFile->fileName(), m_mcpFile ? m_mcpFile->fileName() : QString());
    QString program;
    QStringList wrapped;
    QString error;
    if (!resolveCommand(m_provider.baseUrl, args, &program, &wrapped, &error)) {
        end(RunOutcome::Failed, error);
        return;
    }

    m_process = new QProcess(this);
    m_process->setProgram(program);
    m_process->setArguments(wrapped);
    m_process->setWorkingDirectory(room->location.path);
    m_process->setProcessEnvironment(processEnvironment(m_provider.billing));
    connect(m_process, &QProcess::readyReadStandardOutput, this, &ClaudeCodeRun::onStdout);
    connect(m_process, &QProcess::readyReadStandardError, this, [this] {
        m_stderr += m_process->readAllStandardError();
        if (m_stderr.size() > 16384)
            m_stderr = m_stderr.right(16384);
    });
    connect(m_process, &QProcess::finished, this, &ClaudeCodeRun::onFinished);
    connect(m_process, &QProcess::errorOccurred, this, [this, program](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            end(RunOutcome::Failed, tr("Could not start Claude Code (%1).").arg(program));
    });

    output(tr("— Starting \"%1\" with Claude Code").arg(task->title));
    setState(static_cast<int>(AgentState::Thinking));
    m_process->start();
    // The task goes in on stdin; closing it tells Claude Code that is all.
    m_process->write(TaskPrompt::task(*task, setup().inbox).toUtf8());
    m_process->closeWriteChannel();
}

void ClaudeCodeRun::halt()
{
    if (m_mcp && !m_token.isEmpty())
        m_mcp->revokeToken(m_token); // cancels any question still waiting
    m_token.clear();
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000); // so its files can be removed
        m_process->deleteLater();
        m_process = nullptr;
    }
    m_mcpFile.reset(); // the token is revoked; remove the file that held it
}

void ClaudeCodeRun::onStdout()
{
    m_buffer += m_process->readAllStandardOutput();
    qsizetype newline;
    while ((newline = m_buffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_buffer.left(newline).trimmed();
        m_buffer.remove(0, newline + 1);
        if (line.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            handleEvent(doc.object());
        else
            output(QString::fromUtf8(line).left(300)); // not JSON: show it as it is
    }
}

void ClaudeCodeRun::handleEvent(const QJsonObject& event)
{
    const QString type = event.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("assistant")) {
        const QJsonArray content = event.value(QStringLiteral("message"))
                                       .toObject()
                                       .value(QStringLiteral("content"))
                                       .toArray();
        for (const QJsonValue& v : content) {
            const QJsonObject block = v.toObject();
            const QString kind = block.value(QStringLiteral("type")).toString();
            if (kind == QLatin1String("text")) {
                const QString text = block.value(QStringLiteral("text")).toString();
                for (const QString& line : text.split(QLatin1Char('\n'))) {
                    if (!line.trimmed().isEmpty())
                        output(line);
                }
                setState(static_cast<int>(AgentState::Thinking));
            } else if (kind == QLatin1String("tool_use")) {
                const QString what = describeToolUse(block);
                output(QStringLiteral("▶ %1").arg(what));
                setState(static_cast<int>(AgentState::Working), what);
            }
        }
    } else if (type == QLatin1String("user")) {
        // Tool results: show failures; Claude Code's refusals land here too.
        const QJsonArray content = event.value(QStringLiteral("message"))
                                       .toObject()
                                       .value(QStringLiteral("content"))
                                       .toArray();
        for (const QJsonValue& v : content) {
            const QJsonObject block = v.toObject();
            if (block.value(QStringLiteral("type")).toString() != QLatin1String("tool_result"))
                continue;
            if (block.value(QStringLiteral("is_error")).toBool()) {
                QString text = block.value(QStringLiteral("content")).toString();
                if (text.isEmpty() && block.value(QStringLiteral("content")).isArray())
                    text = block.value(QStringLiteral("content"))
                               .toArray()
                               .first()
                               .toObject()
                               .value(QStringLiteral("text"))
                               .toString();
                output(
                    QStringLiteral("  ✗ %1").arg(text.section(QLatin1Char('\n'), 0, 0).left(200)));
            }
        }
        setState(static_cast<int>(AgentState::Thinking));
    } else if (type == QLatin1String("result")) {
        m_sawResult = true;
        m_resultIsError = event.value(QStringLiteral("is_error")).toBool()
            || event.value(QStringLiteral("subtype")).toString() != QLatin1String("success");
        m_finalText = event.value(QStringLiteral("result")).toString();
        if (setup().ledger) {
            const QJsonObject u = event.value(QStringLiteral("usage")).toObject();
            UsageRecord usage;
            usage.providerId = m_provider.id;
            usage.agentId = agentId();
            usage.roomId = m_roomId;
            usage.model = m_provider.defaultModel;
            usage.billing = m_provider.billing;
            usage.requests = qMax(1, event.value(QStringLiteral("num_turns")).toInt(1));
            usage.inputTokens = u.value(QStringLiteral("input_tokens")).toInteger()
                + u.value(QStringLiteral("cache_read_input_tokens")).toInteger()
                + u.value(QStringLiteral("cache_creation_input_tokens")).toInteger();
            usage.outputTokens = u.value(QStringLiteral("output_tokens")).toInteger();
            // On a subscription there is no per-call charge; Claude Code's
            // own estimate is kept in the note for reference.
            const double estimate = event.value(QStringLiteral("total_cost_usd")).toDouble();
            if (m_provider.billing == BillingKind::ApiKey)
                usage.costUsd = estimate;
            else if (estimate > 0)
                usage.note
                    = tr("Claude Code's estimate at API prices: $%1").arg(estimate, 0, 'f', 4);
            setup().ledger->record(usage);
            m_totals.turns = usage.requests;
            m_totals.inputTokens = usage.inputTokens;
            m_totals.outputTokens = usage.outputTokens;
            m_totals.costUsd = usage.costUsd;
        }
    }
}

void ClaudeCodeRun::onFinished(int exitCode, QProcess::ExitStatus status)
{
    if (hasEnded())
        return;
    m_buffer += '\n';
    onStdout();
    if (!m_sawResult) {
        const QString detail = QString::fromUtf8(m_stderr).trimmed().section(QLatin1Char('\n'), -3);
        end(RunOutcome::Failed,
            status == QProcess::CrashExit
                ? tr("Claude Code crashed.")
                : tr("Claude Code exited (code %1) without a result%2")
                      .arg(exitCode)
                      .arg(detail.isEmpty() ? QString() : QStringLiteral(": ") + detail));
        return;
    }
    QString summary;
    const RunOutcome outcome = outcomeFrom(m_finalText, m_resultIsError, &summary);
    end(outcome, summary);
}

} // namespace thunderhead::core
