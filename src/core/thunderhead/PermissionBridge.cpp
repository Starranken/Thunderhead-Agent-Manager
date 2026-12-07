#include "core/thunderhead/PermissionBridge.h"

#include "core/mcp/McpServer.h"
#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/tools/ToolRuntime.h"

#include <QJsonDocument>
#include <QUrl>

#include <memory>

namespace thunderhead::core {

PermissionBridge::PermissionBridge(Workspace& workspace, ApprovalQueue* approvals,
    const SafetySwitch* safety, const SpendLedger* ledger, ActivityMonitor* monitor,
    QObject* parent)
    : QObject(parent)
    , m_workspace(workspace)
    , m_approvals(approvals)
    , m_safety(safety)
    , m_ledger(ledger)
    , m_monitor(monitor)
{
}

QString PermissionBridge::allowAnswer(const QJsonObject& input)
{
    return QString::fromUtf8(QJsonDocument(
        QJsonObject { { QStringLiteral("behavior"), QStringLiteral("allow") },
            { QStringLiteral("updatedInput"),
                input } }).toJson(QJsonDocument::Compact));
}

QString PermissionBridge::denyAnswer(const QString& message)
{
    return QString::fromUtf8(QJsonDocument(
        QJsonObject { { QStringLiteral("behavior"), QStringLiteral("deny") },
            { QStringLiteral("message"),
                message } }).toJson(QJsonDocument::Compact));
}

bool PermissionBridge::isCompoundCommand(const QString& command)
{
    static const QString shellSyntax = QStringLiteral(";&|<>$`(){}\n\r");
    for (const QChar c : command) {
        if (shellSyntax.contains(c))
            return true;
    }
    // A leading "NAME=value" sets an environment variable for the command.
    const QStringList words = splitCommand(command);
    return !words.isEmpty() && words.first().contains(QLatin1Char('='));
}

QStringList PermissionBridge::splitCommand(const QString& command)
{
    QStringList words;
    QString current;
    bool inWord = false;
    QChar quote;
    for (const QChar c : command) {
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
            else
                current += c;
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            inWord = true;
        } else if (c.isSpace()) {
            if (inWord)
                words << current;
            current.clear();
            inWord = false;
        } else {
            current += c;
            inWord = true;
        }
    }
    if (inWord)
        words << current;
    return words;
}

PermissionBridge::Mapping PermissionBridge::map(const QString& agentId, const QString& projectDir,
    const QString& toolName, const QJsonObject& input)
{
    Mapping m;
    m.action.agentId = agentId;
    m.action.workingDir = projectDir;
    auto str = [&input](const char* key) { return input.value(QLatin1String(key)).toString(); };

    if (toolName.startsWith(QStringLiteral("mcp__%1__").arg(QLatin1String(McpServer::kServerName)))
        || toolName == QLatin1String("TodoWrite") || toolName == QLatin1String("TodoRead")) {
        m.allowOutright = true; // the app's own tools, and Claude Code's to-do list
        return m;
    }

    if (toolName == QLatin1String("Bash") || toolName == QLatin1String("PowerShell")) {
        const QString command = str("command").trimmed();
        if (command.isEmpty()) {
            m.denyReason = tr("The command is empty.");
            return m;
        }
        m.action.summary = tr("Run: %1").arg(command.left(400));
        if (isCompoundCommand(command)) {
            // Only the user can judge a whole command line; nothing about it
            // can be remembered as "always allow".
            m.action.kind = ActionKind::RunCommand;
            m.askReason = tr("This is a shell command line with more than one command or shell "
                             "syntax. Check all of it before approving.");
            return m;
        }
        const QStringList words = splitCommand(command);
        if (words.first() == QLatin1String("git")) {
            m.action.kind = ActionKind::Git;
            m.action.gitAction = words.value(1);
            m.action.arguments = words.mid(2);
            if (m.action.gitAction.isEmpty()) {
                m.denyReason = tr("Name a git action, e.g. git status.");
                return m;
            }
            if (const QString problem = ToolRuntime::checkGitArguments(m.action.arguments);
                !problem.isEmpty())
                m.denyReason = problem;
            return m;
        }
        m.action.kind = ActionKind::RunCommand;
        m.action.program = words.first();
        m.action.arguments = words.mid(1);
        return m;
    }

    if (toolName == QLatin1String("Write") || toolName == QLatin1String("Edit")
        || toolName == QLatin1String("MultiEdit") || toolName == QLatin1String("NotebookEdit")) {
        m.action.kind = ActionKind::WriteFile;
        m.action.path
            = toolName == QLatin1String("NotebookEdit") ? str("notebook_path") : str("file_path");
    } else if (toolName == QLatin1String("Read") || toolName == QLatin1String("NotebookRead")) {
        m.action.kind = ActionKind::ReadFile;
        m.action.path = str("file_path").isEmpty() ? str("notebook_path") : str("file_path");
    } else if (toolName == QLatin1String("Glob") || toolName == QLatin1String("Grep")
        || toolName == QLatin1String("LS")) {
        m.action.kind = ActionKind::ListDir;
        m.action.path = str("path").isEmpty() ? QStringLiteral(".") : str("path");
    } else if (toolName == QLatin1String("WebFetch")) {
        m.action.kind = ActionKind::Network;
        m.action.host = QUrl(str("url")).host();
        m.action.summary = tr("Fetch %1").arg(str("url").left(300));
        if (m.action.host.isEmpty())
            m.denyReason = tr("That is not a web address.");
        return m;
    } else if (toolName == QLatin1String("WebSearch")) {
        m.denyReason = tr("Web search is not available to agents yet.");
        return m;
    } else {
        // Anything else is shown to the user as it is.
        m.action.kind = ActionKind::Other;
        m.action.summary
            = tr("Use Claude Code's %1 tool: %2")
                  .arg(toolName,
                      QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Compact))
                          .left(300));
        return m;
    }
    if (m.action.path.isEmpty())
        m.denyReason = tr("No file was named.");
    return m;
}

void PermissionBridge::handle(McpCall* call)
{
    const QString agentId = call->client().agentId;
    const QString toolName = call->arguments().value(QStringLiteral("tool_name")).toString();
    const QJsonObject input = call->arguments().value(QStringLiteral("input")).toObject();
    if (toolName.isEmpty()) {
        call->finish(denyAnswer(tr("No tool was named.")));
        return;
    }

    QString projectDir;
    if (const Agent* agent = m_workspace.agent(agentId)) {
        if (const Room* room = m_workspace.room(agent->roomId);
            room && room->location.kind == LocationKind::Local)
            projectDir = room->location.path;
    }
    const Mapping m = map(agentId, projectDir, toolName, input);
    if (m.allowOutright) {
        call->finish(allowAnswer(input));
        return;
    }
    if (!m.denyReason.isEmpty()) {
        call->finish(denyAnswer(m.denyReason));
        return;
    }

    const PermissionEnforcer enforcer(m_workspace, m_safety, m_ledger);
    Decision decision = enforcer.check(m.action);
    if (decision.verdict != Verdict::Deny && !m.askReason.isEmpty())
        decision = { Verdict::NeedsApproval, m.askReason };
    switch (decision.verdict) {
    case Verdict::Allow:
        call->finish(allowAnswer(input));
        return;
    case Verdict::Deny:
        call->finish(denyAnswer(tr("Not allowed: %1 Do not retry it.").arg(decision.reason)));
        return;
    case Verdict::NeedsApproval:
        break;
    }
    if (!m_approvals) {
        call->finish(denyAnswer(tr("This needs the user's approval, which is not available.")));
        return;
    }

    if (m_monitor)
        m_monitor->setState(agentId, AgentState::WaitingApproval, m.action.describe());
    const QString approvalId = m_approvals->submit(m.action, decision.reason);
    QPointer<McpCall> guard(call);
    QPointer<ActivityMonitor> monitor = m_monitor;
    QPointer<ApprovalQueue> approvals = m_approvals;
    const QString detail = m.action.describe();
    auto answer = [guard, monitor, approvals, approvalId, agentId, detail, input](bool approved) {
        if (monitor)
            monitor->setState(agentId, AgentState::Working, detail);
        if (!guard)
            return;
        if (approved) {
            guard->finish(allowAnswer(input));
            return;
        }
        const ApprovalRequest* r = approvals ? approvals->request(approvalId) : nullptr;
        const QString note
            = r && !r->note.isEmpty() ? QStringLiteral(" (%1)").arg(r->note) : QString();
        guard->finish(denyAnswer(
            tr("The user did not approve this%1. Do not retry it; find another way or say "
               "you are blocked.")
                .arg(note)));
    };
    connect(m_approvals, &ApprovalQueue::decided, call,
        [approvalId, answer](const QString& id, bool approved) {
            if (id == approvalId)
                answer(approved);
        });
    // If the agent stops waiting (its run ended), so does the request.
    connect(call, &McpCall::cancelled, this, [approvals, approvalId] {
        if (approvals)
            approvals->cancel(approvalId, tr("The agent stopped waiting."));
    });
    // Decided during submit() (an automatic policy, a test)?
    if (const ApprovalRequest* r = m_approvals->request(approvalId);
        r && r->status != ApprovalRequest::Status::Pending)
        answer(r->status == ApprovalRequest::Status::Approved);
}

} // namespace thunderhead::core
