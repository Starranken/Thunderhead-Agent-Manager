#include "core/tools/ToolRuntime.h"

#include "core/bus/MessageBus.h"
#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <QTimer>

namespace thunderhead::core {

namespace {

QJsonObject schema(const QJsonObject& properties, const QStringList& required)
{
    return {
        { QStringLiteral("type"), QStringLiteral("object") },
        { QStringLiteral("properties"), properties },
        { QStringLiteral("required"), QJsonArray::fromStringList(required) },
        { QStringLiteral("additionalProperties"), false },
    };
}

QJsonObject stringProp(const QString& description)
{
    return { { QStringLiteral("type"), QStringLiteral("string") },
        { QStringLiteral("description"), description } };
}

QJsonObject stringListProp(const QString& description)
{
    return { { QStringLiteral("type"), QStringLiteral("array") },
        { QStringLiteral("items"),
            QJsonObject { { QStringLiteral("type"), QStringLiteral("string") } } },
        { QStringLiteral("description"), description } };
}

QStringList stringList(const QJsonValue& value)
{
    QStringList result;
    for (const QJsonValue& v : value.toArray())
        result << v.toString();
    return result;
}

ToolOutcome failure(const QString& message)
{
    ToolOutcome o;
    o.ok = false;
    o.output = message;
    return o;
}

QString truncated(QByteArray data, qint64 cap)
{
    const bool cut = data.size() > cap;
    if (cut)
        data.truncate(cap);
    QString text = QString::fromUtf8(data);
    if (cut)
        text += QStringLiteral("\n[output truncated at %1 KB]").arg(cap / 1024);
    return text;
}

} // namespace

struct ToolRuntime::Pending {
    QString agentId;
    Done done;
    QString approvalId; // while waiting for the user
    QPointer<QProcess> process; // while a command runs
    // What to run once approved.
    ToolContext context;
    QString tool;
    QJsonObject args;
    ActionRequest action;
};

ToolRuntime::ToolRuntime(Workspace& workspace, ActivityMonitor* monitor, ApprovalQueue* approvals,
    const SafetySwitch* safety, const SpendLedger* ledger, QObject* parent)
    : QObject(parent)
    , m_workspace(workspace)
    , m_monitor(monitor)
    , m_approvals(approvals)
    , m_safety(safety)
    , m_ledger(ledger)
    , m_emptyHooksDir(std::make_unique<QTemporaryDir>())
{
    if (m_approvals) {
        connect(m_approvals, &ApprovalQueue::decided, this,
            [this](const QString& approvalId, bool approved) {
                for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it) {
                    if (it.value()->approvalId == approvalId) {
                        onDecision(it.key(), approved);
                        return;
                    }
                }
            });
    }
}

ToolRuntime::~ToolRuntime()
{
    for (const auto& p : std::as_const(m_pending)) {
        if (p->process) {
            p->process->disconnect();
            p->process->kill();
            p->process->waitForFinished(1000);
        }
    }
    m_pending.clear();
}

void ToolRuntime::setMessageBus(MessageBus* bus)
{
    m_bus = bus;
}

bool ToolRuntime::hasMessaging() const
{
    return !m_bus.isNull();
}

// ------------------------------------------------------------------ Specs

QList<ToolSpec> ToolRuntime::specsFor(const QStringList& roleTools, bool messaging)
{
    QList<ToolSpec> specs;
    auto has = [&](const char* name) { return roleTools.contains(QLatin1String(name)); };

    if (has("read_file"))
        specs << ToolSpec { QStringLiteral("read_file"),
            QStringLiteral("Read a text file. Paths are relative to the project folder."),
            schema({ { QStringLiteral("path"), stringProp(QStringLiteral("File to read")) } },
                { QStringLiteral("path") }) };
    if (has("list_dir"))
        specs << ToolSpec { QStringLiteral("list_dir"),
            QStringLiteral("List a folder. Paths are relative to the project folder; \".\" is the "
                           "project folder."),
            schema({ { QStringLiteral("path"), stringProp(QStringLiteral("Folder to list")) } },
                { QStringLiteral("path") }) };
    if (has("write_file"))
        specs << ToolSpec { QStringLiteral("write_file"),
            QStringLiteral("Create or replace a text file with the given content. Folders are "
                           "created as needed."),
            schema({ { QStringLiteral("path"), stringProp(QStringLiteral("File to write")) },
                       { QStringLiteral("content"),
                           stringProp(QStringLiteral("The complete new content")) } },
                { QStringLiteral("path"), QStringLiteral("content") }) };
    if (has("run_command"))
        specs << ToolSpec { QStringLiteral("run_command"),
            QStringLiteral(
                "Run a program (not a shell: no pipes, redirection or &&) in the project folder. "
                "Returns its exit code and output. Programs not on your list need the user's "
                "approval."),
            schema({ { QStringLiteral("program"),
                         stringProp(QStringLiteral("Program name, e.g. pytest")) },
                       { QStringLiteral("args"),
                           stringListProp(QStringLiteral("Arguments, one per item")) } },
                { QStringLiteral("program"), QStringLiteral("args") }) };
    if (has("git"))
        specs << ToolSpec { QStringLiteral("git"),
            QStringLiteral("Run a git command in the project folder, e.g. action \"status\" or "
                           "\"commit\" with "
                           "args [\"-m\", \"message\"]. Pushing always needs the user's approval."),
            schema({ { QStringLiteral("action"),
                         stringProp(QStringLiteral(
                             "status, diff, log, add, commit, branch, checkout or push")) },
                       { QStringLiteral("args"),
                           stringListProp(QStringLiteral("Arguments after the action")) } },
                { QStringLiteral("action"), QStringLiteral("args") }) };

    if (messaging) {
        specs << ToolSpec { QStringLiteral("send_message"),
            QStringLiteral("Send a short message to another room (team) along the hallways."),
            schema({ { QStringLiteral("to_room"), stringProp(QStringLiteral("Room id or name")) },
                       { QStringLiteral("text"), stringProp(QStringLiteral("The message")) } },
                { QStringLiteral("to_room"), QStringLiteral("text") }) };
        specs << ToolSpec { QStringLiteral("ask_thunderhead"),
            QStringLiteral("Ask your manager, the Thunderhead, for a decision or information."),
            schema({ { QStringLiteral("question"), stringProp(QStringLiteral("What you need")) } },
                { QStringLiteral("question") }) };
    }

    specs << ToolSpec { QStringLiteral("complete_task"),
        QStringLiteral("Call when your task is finished. Summarise what you did and what changed, "
                       "in a few sentences."),
        schema({ { QStringLiteral("summary"), stringProp(QStringLiteral("What you did")) } },
            { QStringLiteral("summary") }) };
    specs << ToolSpec { QStringLiteral("block_task"),
        QStringLiteral("Call when you cannot finish the task. Explain what is in the way and what "
                       "would unblock it."),
        schema({ { QStringLiteral("reason"), stringProp(QStringLiteral("What is in the way")) } },
            { QStringLiteral("reason") }) };
    return specs;
}

// ------------------------------------------------------------------ Validation

bool ToolRuntime::isInsideGitFolder(const QString& resolvedPath)
{
    const QStringList parts = QDir::fromNativeSeparators(resolvedPath).split(QLatin1Char('/'));
    for (const QString& part : parts) {
        if (part.compare(QLatin1String(".git"), Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

QString ToolRuntime::checkGitArguments(const QStringList& args)
{
    // Options that change which repository, which programs or which
    // configuration git uses would bypass the checks on the action.
    static const QStringList exact = { QStringLiteral("-c"), QStringLiteral("-C") };
    static const QStringList prefixes = { QStringLiteral("--config"), QStringLiteral("--git-dir"),
        QStringLiteral("--work-tree"), QStringLiteral("--exec-path"), QStringLiteral("--exec"),
        QStringLiteral("--upload-pack"), QStringLiteral("--receive-pack"),
        QStringLiteral("--namespace"), QStringLiteral("--super-prefix"),
        QStringLiteral("--template"),
        // These write files anywhere, or run configured external programs.
        QStringLiteral("--output"), QStringLiteral("--ext-diff"), QStringLiteral("--textconv") };
    for (const QString& arg : args) {
        if (exact.contains(arg))
            return tr("The git option \"%1\" is not allowed.").arg(arg);
        for (const QString& p : prefixes) {
            if (arg.startsWith(p))
                return tr("The git option \"%1\" is not allowed.").arg(arg);
        }
    }
    return {};
}

bool ToolRuntime::buildAction(const ToolContext& context, const QString& tool,
    const QJsonObject& args, ActionRequest* action, QString* error) const
{
    action->agentId = context.agentId;
    action->workingDir = context.workingDir;
    auto requireString = [&](const char* key) -> QString {
        const QJsonValue v = args.value(QLatin1String(key));
        if (!v.isString() || v.toString().isEmpty())
            *error = tr("\"%1\" needs a \"%2\" argument.").arg(tool, QLatin1String(key));
        return v.toString();
    };

    if (tool == QLatin1String("read_file")) {
        action->kind = ActionKind::ReadFile;
        action->path = requireString("path");
    } else if (tool == QLatin1String("list_dir")) {
        action->kind = ActionKind::ListDir;
        action->path = args.value(QStringLiteral("path")).toString(QStringLiteral("."));
        if (action->path.isEmpty())
            action->path = QStringLiteral(".");
    } else if (tool == QLatin1String("write_file")) {
        action->kind = ActionKind::WriteFile;
        action->path = requireString("path");
        if (!args.value(QStringLiteral("content")).isString())
            *error = tr("\"write_file\" needs a \"content\" argument.");
    } else if (tool == QLatin1String("run_command")) {
        action->kind = ActionKind::RunCommand;
        action->program = requireString("program");
        action->arguments = stringList(args.value(QStringLiteral("args")));
    } else if (tool == QLatin1String("git")) {
        action->kind = ActionKind::Git;
        action->gitAction = requireString("action");
        action->arguments = stringList(args.value(QStringLiteral("args")));
    } else {
        *error = tr("There is no tool called \"%1\".").arg(tool);
    }
    return error->isEmpty();
}

// ------------------------------------------------------------------ Running

void ToolRuntime::run(const ToolContext& context, const ToolCall& call, Done done)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(call.argumentsJson.toUtf8(), &parseError);
    const QJsonObject args = doc.object();
    if (!call.argumentsJson.trimmed().isEmpty()
        && (parseError.error != QJsonParseError::NoError || !doc.isObject())) {
        done(failure(tr("The arguments for %1 were not a valid JSON object.").arg(call.name)));
        return;
    }

    // Task tools need no permission.
    if (call.name == QLatin1String("complete_task") || call.name == QLatin1String("block_task")) {
        ToolOutcome o;
        o.endsTask = true;
        o.taskCompleted = call.name == QLatin1String("complete_task");
        o.summary
            = args.value(o.taskCompleted ? QStringLiteral("summary") : QStringLiteral("reason"))
                  .toString()
                  .trimmed();
        o.output = o.taskCompleted ? tr("Task marked done.") : tr("Task marked blocked.");
        done(o);
        return;
    }

    // Messages go through the bus, which checks the route.
    if (call.name == QLatin1String("send_message")
        || call.name == QLatin1String("ask_thunderhead")) {
        if (!m_bus) {
            done(failure(tr("Messaging is not available.")));
            return;
        }
        const bool ask = call.name == QLatin1String("ask_thunderhead");
        QString target = ask ? Workspace::thunderheadRoomId()
                             : args.value(QStringLiteral("to_room")).toString().trimmed();
        if (!ask && !m_workspace.room(target)) {
            for (const Room& r : m_workspace.rooms()) {
                if (r.name.compare(target, Qt::CaseInsensitive) == 0)
                    target = r.id;
            }
        }
        QString sendError;
        const QString id = m_bus->send(context.agentId, target,
            args.value(ask ? QStringLiteral("question") : QStringLiteral("text")).toString(),
            &sendError);
        if (id.isEmpty()) {
            done(failure(sendError));
            return;
        }
        ToolOutcome o;
        o.output = ask ? tr("The Thunderhead has your question. Carry on with what you can, or "
                            "call block_task if you cannot continue without an answer.")
                       : tr("Sent.");
        done(o);
        return;
    }

    ActionRequest action;
    QString error;
    if (!buildAction(context, call.name, args, &action, &error)) {
        done(failure(error));
        return;
    }

    const PermissionEnforcer enforcer(m_workspace, m_safety, m_ledger);
    const Decision decision = enforcer.check(action);
    switch (decision.verdict) {
    case Verdict::Allow:
        execute(context, call.name, args, action, done);
        return;
    case Verdict::Deny:
        done(failure(tr("Not allowed: %1").arg(decision.reason)));
        return;
    case Verdict::NeedsApproval:
        break;
    }
    if (!m_approvals) {
        done(failure(
            tr("This needs the user's approval, which is not available: %1").arg(decision.reason)));
        return;
    }

    auto pending = std::make_shared<Pending>();
    pending->agentId = context.agentId;
    pending->done = std::move(done);
    pending->context = context;
    pending->tool = call.name;
    pending->args = args;
    pending->action = action;
    const QString key = newId();
    m_pending.insert(key, pending);
    if (m_monitor)
        m_monitor->setState(context.agentId, AgentState::WaitingApproval, action.describe());
    pending->approvalId = m_approvals->submit(action, decision.reason);
    // Someone may have decided during submit() (an automatic policy, a
    // test); the decided() signal came before we knew the id, so check.
    if (const ApprovalRequest* r = m_approvals->request(pending->approvalId);
        r && r->status != ApprovalRequest::Status::Pending)
        onDecision(key, r->status == ApprovalRequest::Status::Approved);
}

void ToolRuntime::execute(const ToolContext& context, const QString& tool, const QJsonObject& args,
    const ActionRequest& action, Done done)
{
    const QString path = PermissionEnforcer::resolvePath(action.path, context.workingDir);

    if (tool == QLatin1String("read_file")) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return done(failure(tr("Cannot read %1: %2").arg(action.path, file.errorString())));
        const QByteArray head = file.peek(8192);
        if (head.contains('\0'))
            return done(
                failure(tr("%1 is a binary file (%2 bytes).").arg(action.path).arg(file.size())));
        ToolOutcome o;
        o.output = truncated(file.read(kMaxReadBytes + 1), kMaxReadBytes);
        return done(o);
    }

    if (tool == QLatin1String("list_dir")) {
        QDir dir(path);
        if (!dir.exists())
            return done(failure(tr("%1 is not a folder.").arg(action.path)));
        QStringList lines;
        const QFileInfoList entries = dir.entryInfoList(
            QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDir::DirsFirst | QDir::Name);
        for (const QFileInfo& info : entries) {
            if (lines.size() >= 500) {
                lines << tr("... and %1 more").arg(entries.size() - 500);
                break;
            }
            lines << (info.isDir()
                    ? info.fileName() + QLatin1Char('/')
                    : QStringLiteral("%1 (%2 bytes)").arg(info.fileName()).arg(info.size()));
        }
        ToolOutcome o;
        o.output = lines.isEmpty() ? tr("(empty)") : lines.join(QLatin1Char('\n'));
        return done(o);
    }

    if (tool == QLatin1String("write_file")) {
        if (isInsideGitFolder(path))
            return done(failure(tr("Writing inside a .git folder is not allowed.")));
        if (!QDir().mkpath(QFileInfo(path).absolutePath()))
            return done(failure(tr("Cannot create the folder for %1.").arg(action.path)));
        QSaveFile file(path);
        const QByteArray data = args.value(QStringLiteral("content")).toString().toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
            return done(failure(tr("Cannot write %1: %2").arg(action.path, file.errorString())));
        ToolOutcome o;
        o.output = tr("Wrote %1 bytes to %2.").arg(data.size()).arg(action.path);
        return done(o);
    }

    if (tool == QLatin1String("run_command")) {
        const QString dir = action.workingDir.isEmpty() ? context.workingDir : action.workingDir;
        return runProcess(context, action.program, action.arguments, dir, false, done);
    }

    if (tool == QLatin1String("git")) {
        if (const QString problem = checkGitArguments(action.arguments); !problem.isEmpty())
            return done(failure(problem));
        QStringList gitArgs = { QStringLiteral("--no-pager"), QStringLiteral("-c"),
            QStringLiteral("core.hooksPath=") + QDir::fromNativeSeparators(m_emptyHooksDir->path()),
            QStringLiteral("-c"), QStringLiteral("core.fsmonitor=false"), action.gitAction };
        gitArgs += action.arguments;
        return runProcess(context, QStringLiteral("git"), gitArgs, context.workingDir, true, done);
    }

    done(failure(tr("There is no tool called \"%1\".").arg(tool)));
}

void ToolRuntime::runProcess(const ToolContext& context, const QString& program,
    const QStringList& args, const QString& dir, bool isGit, Done done)
{
    auto pending = std::make_shared<Pending>();
    pending->agentId = context.agentId;
    pending->done = std::move(done);
    const QString key = newId();

    auto* process = new QProcess(this);
    pending->process = process;
    process->setProgram(program);
    process->setArguments(args);
    process->setWorkingDirectory(dir);
    process->setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (isGit) {
        env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
        env.insert(QStringLiteral("GIT_PAGER"), QStringLiteral("cat"));
        env.insert(QStringLiteral("GIT_EDITOR"), QStringLiteral("true")); // never open an editor
    }
    process->setProcessEnvironment(env);
    m_pending.insert(key, pending);

    auto output = std::make_shared<QByteArray>();
    connect(process, &QProcess::readyRead, process, [process, output] {
        const QByteArray chunk = process->readAll();
        if (output->size() <= kMaxOutputBytes)
            output->append(chunk);
    });
    auto* timer = new QTimer(process);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, process, [this, key, process] {
        process->disconnect(this);
        process->kill();
        finishPending(key,
            failure(tr("The command took longer than %1 seconds and was stopped.")
                        .arg(kCommandTimeoutMs / 1000)));
    });
    connect(process, &QProcess::errorOccurred, this,
        [this, key, program](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                finishPending(key,
                    failure(tr("Could not start \"%1\": it is not installed or not on PATH.")
                                .arg(program)));
        });
    connect(process, &QProcess::finished, this,
        [this, key, process, output](int exitCode, QProcess::ExitStatus status) {
            output->append(process->readAll());
            ToolOutcome o;
            o.ok = status == QProcess::NormalExit && exitCode == 0;
            const QString text = truncated(*output, kMaxOutputBytes);
            o.output = status == QProcess::NormalExit
                ? tr("Exit code %1\n%2").arg(exitCode).arg(text)
                : tr("The program crashed.\n%1").arg(text);
            finishPending(key, o);
        });
    timer->start(kCommandTimeoutMs);
    process->start();
}

void ToolRuntime::onDecision(const QString& key, bool approved)
{
    std::shared_ptr<Pending> p = m_pending.value(key);
    if (!p)
        return;
    const QString approvalId = p->approvalId;
    p->approvalId.clear();
    if (m_monitor)
        m_monitor->setState(p->agentId, AgentState::Working, p->action.describe());
    if (!approved) {
        const ApprovalRequest* r = m_approvals ? m_approvals->request(approvalId) : nullptr;
        const QString note
            = r && !r->note.isEmpty() ? QStringLiteral(" (%1)").arg(r->note) : QString();
        finishPending(key,
            failure(tr("The user did not approve this%1. Do not retry it; find another way "
                       "or call block_task.")
                        .arg(note)));
        return;
    }
    // Approved: run it now.
    m_pending.remove(key);
    execute(p->context, p->tool, p->args, p->action, p->done);
}

void ToolRuntime::finishPending(const QString& key, const ToolOutcome& outcome)
{
    std::shared_ptr<Pending> p = m_pending.take(key);
    if (!p)
        return; // already finished or cancelled
    if (p->process)
        p->process->deleteLater();
    if (p->done)
        p->done(outcome);
}

void ToolRuntime::cancelAgent(const QString& agentId)
{
    QStringList keys;
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it) {
        if (it.value()->agentId == agentId)
            keys << it.key();
    }
    for (const QString& key : std::as_const(keys)) {
        std::shared_ptr<Pending> p = m_pending.take(key);
        if (!p)
            continue;
        if (p->process) {
            p->process->disconnect(this);
            p->process->kill();
            p->process->deleteLater();
        }
        if (!p->approvalId.isEmpty() && m_approvals)
            m_approvals->cancel(p->approvalId, tr("The agent was stopped."));
        if (p->done)
            p->done(failure(tr("Stopped.")));
    }
}

} // namespace thunderhead::core
