#include "core/thunderhead/ThunderheadSession.h"

#include "core/mcp/McpServer.h"
#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/runtime/ClaudeCodeRun.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>

namespace thunderhead::core {

namespace {

const QString kToolPrefix = QStringLiteral("mcp__%1__").arg(QLatin1String(McpServer::kServerName));

QString sessionFile(const QString& dir)
{
    return QDir(dir).filePath(QStringLiteral("session.json"));
}

QString thunderheadId()
{
    return Workspace::thunderheadRoomId();
}

// "create_task · Write the script" for the chat.
QString describeToolUse(const QJsonObject& block)
{
    QString name = block.value(QStringLiteral("name")).toString();
    if (name.startsWith(kToolPrefix))
        name = name.mid(kToolPrefix.size());
    const QJsonObject input = block.value(QStringLiteral("input")).toObject();
    for (const char* key :
        { "title", "name", "task", "agent", "room", "to_room", "action", "text", "question" }) {
        const QString value = input.value(QLatin1String(key)).toString().simplified();
        if (!value.isEmpty())
            return QStringLiteral("%1 · %2").arg(name, value.left(120));
    }
    return name;
}

QString firstLine(const QString& text, int max = 200)
{
    return text.trimmed().section(QLatin1Char('\n'), 0, 0).left(max);
}

} // namespace

ThunderheadSession::ThunderheadSession(
    const QString& workDir, ActivityMonitor* monitor, SpendLedger* ledger, QObject* parent)
    : QObject(parent)
    , m_workDir(workDir)
    , m_monitor(monitor)
    , m_ledger(ledger)
{
    m_turnTimer.setSingleShot(true);
    connect(&m_turnTimer, &QTimer::timeout, this, &ThunderheadSession::sendTurn);
    if (!m_workDir.isEmpty()) {
        m_chat.setFile(QDir(m_workDir).filePath(QStringLiteral("chat.json")));
        loadSessionFile();
    }
}

ThunderheadSession::~ThunderheadSession()
{
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000);
    }
}

QString ThunderheadSession::statusText() const
{
    switch (m_status) {
    case Status::Stopped:
        return tr("Not running");
    case Status::Starting:
        return tr("Starting…");
    case Status::Ready:
        return tr("Ready");
    case Status::Busy:
        return tr("Thinking…");
    case Status::Error:
        return m_statusDetail.isEmpty() ? tr("Error") : tr("Error: %1").arg(m_statusDetail);
    }
    return {};
}

bool ThunderheadSession::isRunning() const
{
    return m_process && m_process->state() != QProcess::NotRunning;
}

void ThunderheadSession::setStatus(Status status, const QString& detail)
{
    if (status == m_status && detail == m_statusDetail)
        return;
    m_status = status;
    m_statusDetail = detail;
    emit statusChanged(status);
}

void ThunderheadSession::setMonitorState(int state, const QString& detail)
{
    if (m_monitor)
        m_monitor->setState(thunderheadId(), static_cast<AgentState>(state), detail);
}

// ------------------------------------------------------------------ Turns

void ThunderheadSession::sendUserMessage(const QString& text)
{
    const QString message = text.trimmed();
    if (message.isEmpty())
        return;
    m_chat.append(ChatEntry::Kind::User, message);
    m_pendingUser << message;
    m_active = true;
    scheduleTurn(kUserBatchMs);
}

void ThunderheadSession::notify(const QString& line, bool wake)
{
    m_chat.append(ChatEntry::Kind::Event, line);
    m_pendingEvents << line;
    while (m_pendingEvents.size() > kMaxPendingEvents) {
        m_pendingEvents.removeFirst();
        ++m_droppedEvents;
    }
    if (wake)
        m_wakeRequested = true;
    if (wake && m_active)
        scheduleTurn(m_batchMs);
}

bool ThunderheadSession::hasPendingTurn() const
{
    return !m_pendingUser.isEmpty() || !m_pendingEvents.isEmpty();
}

void ThunderheadSession::scheduleTurn(int delayMs)
{
    if (m_busy)
        return; // sent once the current turn finishes
    if (m_turnTimer.isActive() && m_turnTimer.remainingTime() <= delayMs)
        return;
    m_turnTimer.start(delayMs);
}

QString ThunderheadSession::takeTurnText()
{
    QStringList parts;
    if (!m_pendingEvents.isEmpty()) {
        QStringList lines = m_pendingEvents;
        if (m_droppedEvents > 0)
            lines.prepend(tr("(%1 earlier events were left out)").arg(m_droppedEvents));
        parts << tr("[Events since your last turn]") + QStringLiteral("\n- ")
                + lines.join(QStringLiteral("\n- "));
    }
    const QStringList digest = m_digest ? m_digest() : QStringList();
    if (!digest.isEmpty())
        parts << tr("[Hallway messages between teams]") + QStringLiteral("\n- ")
                + digest.join(QStringLiteral("\n- "));
    if (!m_pendingUser.isEmpty()) {
        const QString said = m_pendingUser.join(QStringLiteral("\n\n"));
        parts << (parts.isEmpty() ? said : tr("[The user says]") + QLatin1Char('\n') + said);
    }
    m_pendingUser.clear();
    m_pendingEvents.clear();
    m_droppedEvents = 0;
    m_wakeRequested = false;
    return parts.join(QStringLiteral("\n\n"));
}

void ThunderheadSession::setHeld(bool held)
{
    m_held = held;
    if (!held && m_active && hasPendingTurn())
        scheduleTurn(0);
}

void ThunderheadSession::sendTurn()
{
    if (m_held || m_busy || !m_active || !hasPendingTurn())
        return;
    if (!ensureStarted()) {
        // The reason is in the chat; what you wrote stays there too.
        m_pendingUser.clear();
        m_active = false;
        return;
    }
    const QString text = takeTurnText();
    m_lastTurn = text;
    const QJsonObject line { { QStringLiteral("type"), QStringLiteral("user") },
        { QStringLiteral("message"),
            QJsonObject { { QStringLiteral("role"), QStringLiteral("user") },
                { QStringLiteral("content"), text } } } };
    m_process->write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
    m_busy = true;
    setStatus(Status::Busy);
    setMonitorState(static_cast<int>(AgentState::Thinking));
    emit turnStarted();
}

// ------------------------------------------------------------------ Process

QStringList ThunderheadSession::buildArguments(const Launch& launch, const QString& sessionId,
    bool resume, const QString& charterFile, const QString& mcpConfigFile)
{
    QStringList args = {
        QStringLiteral("-p"),
        QStringLiteral("--input-format"),
        QStringLiteral("stream-json"),
        QStringLiteral("--output-format"),
        QStringLiteral("stream-json"),
        QStringLiteral("--verbose"),
        // Only the app's server, whatever else the user has configured.
        QStringLiteral("--strict-mcp-config"),
        QStringLiteral("--mcp-config"),
        QDir::toNativeSeparators(mcpConfigFile),
        // Its management tools are allowed; anything else is refused, never asked.
        QStringLiteral("--permission-mode"),
        QStringLiteral("dontAsk"),
        QStringLiteral("--allowedTools"),
        QStringLiteral("mcp__%1").arg(QLatin1String(McpServer::kServerName)),
        QStringLiteral("--disallowedTools"),
        QStringLiteral("Bash,PowerShell,Edit,Write,MultiEdit,NotebookEdit,WebFetch,WebSearch,"
                       "Task,Agent"),
        QStringLiteral("--append-system-prompt-file"),
        QDir::toNativeSeparators(charterFile),
    };
    if (!launch.model.isEmpty())
        args << QStringLiteral("--model") << launch.model;
    args << (resume ? QStringLiteral("--resume") : QStringLiteral("--session-id")) << sessionId;
    return args;
}

bool ThunderheadSession::ensureStarted()
{
    if (isRunning())
        return true;
    auto failStart = [this](const QString& message) {
        m_chat.append(ChatEntry::Kind::Error, message);
        setStatus(Status::Error, message);
        setMonitorState(static_cast<int>(AgentState::Error), message.left(120));
        return false;
    };

    Launch launch;
    QString error;
    if (!m_prepare || !m_prepare(&launch, &error))
        return failStart(error.isEmpty() ? tr("The Thunderhead cannot start.") : error);
    if (!QDir().mkpath(m_workDir))
        return failStart(tr("Cannot create %1.").arg(QDir::toNativeSeparators(m_workDir)));

    const QString charterFile = QDir(m_workDir).filePath(QStringLiteral("charter.md"));
    QSaveFile charter(charterFile);
    if (!charter.open(QIODevice::WriteOnly) || charter.write(launch.charter.toUtf8()) < 0
        || !charter.commit())
        return failStart(tr("Cannot write the Thunderhead's charter."));

    // The MCP config holds this process's token: a private temporary file,
    // removed when the process ends.
    m_mcpFile = std::make_unique<QTemporaryFile>(
        QDir::temp().filePath(QStringLiteral("thunderhead-mcp-XXXXXX.json")));
    if (!m_mcpFile->open() || m_mcpFile->write(launch.mcpConfig) != launch.mcpConfig.size()
        || !m_mcpFile->flush())
        return failStart(tr("Cannot write the MCP configuration."));

    if (m_sessionId.isEmpty()) {
        m_sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_sessionStarted = false;
        saveSessionFile();
    }
    m_resuming = m_sessionStarted;
    const QStringList args
        = buildArguments(launch, m_sessionId, m_resuming, charterFile, m_mcpFile->fileName());
    QString program;
    QStringList wrapped;
    if (!ClaudeCodeRun::resolveCommand(launch.command, args, &program, &wrapped, &error))
        return failStart(error);

    m_launch = launch;
    m_buffer.clear();
    m_stderr.clear();
    m_sawOutput = false;
    m_process = new QProcess(this);
    m_process->setProgram(program);
    m_process->setArguments(wrapped);
    m_process->setWorkingDirectory(m_workDir);
    m_process->setProcessEnvironment(ClaudeCodeRun::processEnvironment(launch.billing));
    connect(m_process, &QProcess::readyReadStandardOutput, this, &ThunderheadSession::onStdout);
    connect(m_process, &QProcess::readyReadStandardError, this, [this] {
        m_stderr += m_process->readAllStandardError();
        if (m_stderr.size() > 16384)
            m_stderr = m_stderr.right(16384);
    });
    connect(m_process, &QProcess::started, this, [this] {
        if (!m_busy)
            setStatus(Status::Ready);
    });
    connect(m_process, &QProcess::finished, this, &ThunderheadSession::onFinished);
    connect(m_process, &QProcess::errorOccurred, this, [this, program](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        killProcess();
        m_busy = false;
        m_chat.append(ChatEntry::Kind::Error, tr("Could not start Claude Code (%1).").arg(program));
        setStatus(Status::Error, tr("Claude Code did not start"));
        setMonitorState(static_cast<int>(AgentState::Error));
        emit turnFinished(false);
    });
    setStatus(Status::Starting);
    m_chat.append(ChatEntry::Kind::Notice,
        m_resuming ? tr("Continuing the conversation with the Thunderhead.")
                   : tr("The Thunderhead is starting (%1).")
                         .arg(launch.model.isEmpty() ? tr("default model") : launch.model));
    m_process->start();
    return true;
}

void ThunderheadSession::killProcess()
{
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000); // a killed process exits at once
        m_process->deleteLater();
        m_process = nullptr;
    }
    m_mcpFile.reset();
}

void ThunderheadSession::stop(const QString& why)
{
    m_turnTimer.stop();
    const bool wasRunning = isRunning();
    killProcess();
    m_busy = false;
    m_active = false;
    setStatus(Status::Stopped);
    setMonitorState(static_cast<int>(AgentState::Idle));
    if (wasRunning && !why.isEmpty())
        m_chat.append(ChatEntry::Kind::Notice, why);
}

void ThunderheadSession::newConversation()
{
    stop();
    m_sessionId.clear();
    m_sessionStarted = false;
    m_retriedFresh = false;
    m_pendingUser.clear();
    m_pendingEvents.clear();
    m_droppedEvents = 0;
    m_wakeRequested = false;
    saveSessionFile();
    m_chat.clear();
}

void ThunderheadSession::onStdout()
{
    m_buffer += m_process->readAllStandardOutput();
    qsizetype newline;
    while ((newline = m_buffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_buffer.left(newline).trimmed();
        m_buffer.remove(0, newline + 1);
        if (line.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (!doc.isObject())
            continue; // not an event (a warning, a banner)
        m_sawOutput = true;
        handleEvent(doc.object());
        if (!m_process)
            return; // stopped while handling it
    }
}

void ThunderheadSession::handleEvent(const QJsonObject& event)
{
    const QString type = event.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("system")) {
        if (event.value(QStringLiteral("subtype")).toString() == QLatin1String("init")) {
            const QString id = event.value(QStringLiteral("session_id")).toString();
            if (!id.isEmpty())
                m_sessionId = id;
            m_sessionStarted = true;
            saveSessionFile();
        }
        return;
    }
    if (type == QLatin1String("assistant")) {
        const QJsonArray content = event.value(QStringLiteral("message"))
                                       .toObject()
                                       .value(QStringLiteral("content"))
                                       .toArray();
        for (const QJsonValue& v : content) {
            const QJsonObject block = v.toObject();
            const QString kind = block.value(QStringLiteral("type")).toString();
            if (kind == QLatin1String("text")) {
                const QString text = block.value(QStringLiteral("text")).toString().trimmed();
                if (!text.isEmpty())
                    m_chat.append(ChatEntry::Kind::Thunderhead, text);
                setMonitorState(static_cast<int>(AgentState::Thinking));
            } else if (kind == QLatin1String("tool_use")) {
                const QString what = describeToolUse(block);
                m_chat.append(ChatEntry::Kind::Tool, what);
                setMonitorState(static_cast<int>(AgentState::Working), what);
            }
        }
        return;
    }
    if (type == QLatin1String("user")) {
        const QJsonArray content = event.value(QStringLiteral("message"))
                                       .toObject()
                                       .value(QStringLiteral("content"))
                                       .toArray();
        for (const QJsonValue& v : content) {
            const QJsonObject block = v.toObject();
            if (block.value(QStringLiteral("type")).toString() != QLatin1String("tool_result")
                || !block.value(QStringLiteral("is_error")).toBool())
                continue;
            QString text = block.value(QStringLiteral("content")).toString();
            if (text.isEmpty() && block.value(QStringLiteral("content")).isArray())
                text = block.value(QStringLiteral("content"))
                           .toArray()
                           .first()
                           .toObject()
                           .value(QStringLiteral("text"))
                           .toString();
            m_chat.append(ChatEntry::Kind::Tool, QStringLiteral("✗ ") + firstLine(text));
        }
        setMonitorState(static_cast<int>(AgentState::Thinking));
        return;
    }
    if (type == QLatin1String("control_request")) {
        // Nothing should ask (dontAsk); if something does, the answer is no.
        const QJsonObject request = event.value(QStringLiteral("request")).toObject();
        const QJsonObject answer { { QStringLiteral("type"), QStringLiteral("control_response") },
            { QStringLiteral("response"),
                QJsonObject { { QStringLiteral("subtype"), QStringLiteral("success") },
                    { QStringLiteral("request_id"), event.value(QStringLiteral("request_id")) },
                    { QStringLiteral("response"),
                        QJsonObject { { QStringLiteral("behavior"), QStringLiteral("deny") },
                            { QStringLiteral("message"),
                                tr("The Thunderhead only uses its management tools.") } } } } } };
        if (request.value(QStringLiteral("subtype")).toString() == QLatin1String("can_use_tool"))
            m_process->write(QJsonDocument(answer).toJson(QJsonDocument::Compact) + '\n');
        return;
    }
    if (type != QLatin1String("result"))
        return;

    const bool isError = event.value(QStringLiteral("is_error")).toBool()
        || event.value(QStringLiteral("subtype")).toString() != QLatin1String("success");
    if (isError) {
        QString message = event.value(QStringLiteral("result")).toString().trimmed();
        if (message.isEmpty())
            message = event.value(QStringLiteral("subtype")).toString();
        m_chat.append(ChatEntry::Kind::Error, tr("The turn ended with an error: %1").arg(message));
    } else {
        m_sessionStarted = true;
        m_retriedFresh = false;
    }
    if (m_ledger) {
        const QJsonObject u = event.value(QStringLiteral("usage")).toObject();
        UsageRecord usage;
        usage.providerId = m_launch.providerId;
        usage.agentId = thunderheadId();
        usage.roomId = thunderheadId();
        usage.model = m_launch.model;
        usage.billing = m_launch.billing;
        usage.requests = qMax(1, event.value(QStringLiteral("num_turns")).toInt(1));
        usage.inputTokens = u.value(QStringLiteral("input_tokens")).toInteger()
            + u.value(QStringLiteral("cache_read_input_tokens")).toInteger()
            + u.value(QStringLiteral("cache_creation_input_tokens")).toInteger();
        usage.outputTokens = u.value(QStringLiteral("output_tokens")).toInteger();
        const double estimate = event.value(QStringLiteral("total_cost_usd")).toDouble();
        if (m_launch.billing == BillingKind::ApiKey)
            usage.costUsd = estimate;
        else if (estimate > 0)
            usage.note = tr("Claude Code's estimate at API prices: $%1").arg(estimate, 0, 'f', 4);
        m_ledger->record(usage);
    }

    m_busy = false;
    setStatus(Status::Ready);
    setMonitorState(static_cast<int>(isError ? AgentState::Error : AgentState::Idle));
    emit turnFinished(!isError);
    if (!m_pendingUser.isEmpty())
        scheduleTurn(kUserBatchMs);
    else if (m_wakeRequested && hasPendingTurn())
        scheduleTurn(m_batchMs);
}

void ThunderheadSession::onFinished(int exitCode, QProcess::ExitStatus status)
{
    if (!m_process)
        return;
    m_buffer += '\n';
    onStdout();
    const bool wasBusy = m_busy;
    const QString detail
        = QString::fromUtf8(m_stderr).trimmed().section(QLatin1Char('\n'), -3).left(400);
    m_process->deleteLater();
    m_process = nullptr;
    m_mcpFile.reset();
    m_busy = false;

    // Ended before saying anything: a conversation that cannot be resumed
    // (deleted, or from another machine), or an id the CLI already has (the
    // app stopped before it could note that). Start a new conversation,
    // once, and resend the turn.
    if (!m_sawOutput && !m_retriedFresh) {
        m_retriedFresh = true;
        m_sessionId.clear();
        m_sessionStarted = false;
        saveSessionFile();
        if (m_resuming)
            m_chat.append(ChatEntry::Kind::Notice,
                tr("The previous conversation could not be continued; starting a new one."));
        if (wasBusy && !m_lastTurn.isEmpty())
            m_pendingUser.prepend(m_lastTurn);
        setStatus(Status::Stopped);
        if (hasPendingTurn())
            scheduleTurn(0);
        return;
    }

    const QString message = status == QProcess::CrashExit
        ? tr("The Thunderhead's process crashed.")
        : tr("The Thunderhead's process ended (exit code %1).").arg(exitCode);
    m_chat.append(
        ChatEntry::Kind::Error, detail.isEmpty() ? message : message + QLatin1Char(' ') + detail);
    setStatus(Status::Error, detail.isEmpty() ? message : detail);
    setMonitorState(static_cast<int>(AgentState::Error), message);
    if (wasBusy)
        emit turnFinished(false);
}

// ------------------------------------------------------------------ Session file

void ThunderheadSession::loadSessionFile()
{
    QFile file(sessionFile(m_workDir));
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
    const QString id = o.value(QStringLiteral("sessionId")).toString();
    if (!QUuid::fromString(id).isNull()) {
        m_sessionId = id;
        m_sessionStarted = o.value(QStringLiteral("started")).toBool();
    }
}

void ThunderheadSession::saveSessionFile() const
{
    if (m_workDir.isEmpty() || !QDir().mkpath(m_workDir))
        return;
    QSaveFile file(sessionFile(m_workDir));
    const QByteArray data = QJsonDocument(QJsonObject { { QStringLiteral("formatVersion"), 1 },
                                              { QStringLiteral("sessionId"), m_sessionId },
                                              { QStringLiteral("started"), m_sessionStarted } })
                                .toJson(QJsonDocument::Indented);
    if (file.open(QIODevice::WriteOnly) && file.write(data) == data.size())
        file.commit();
}

} // namespace thunderhead::core
