#pragma once

#include "core/providers/ChatTypes.h"
#include "core/safety/Action.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTemporaryDir>

#include <functional>
#include <memory>

namespace thunderhead::core {

class ActivityMonitor;
class ApprovalQueue;
class MessageBus;
class SafetySwitch;
class SpendLedger;
class Workspace;

// Who is calling a tool, and where.
struct ToolContext {
    QString agentId;
    QString roomId;
    QString taskId;
    QString workingDir; // the project folder; relative paths resolve against it
};

struct ToolOutcome {
    bool ok = true;
    QString output; // returned to the model
    // complete_task / block_task end the agent's turn on the task.
    bool endsTask = false;
    bool taskCompleted = false;
    QString summary;
};

// The tools a model-API agent can call, and their execution. Every call is
// turned into an ActionRequest and checked by the PermissionEnforcer; calls
// that need approval wait in the ApprovalQueue (the agent shows "waiting for
// approval"), and nothing runs until the user approves.
//
// Hardening beyond the profile checks:
//  - writes into a ".git" folder are refused (git hooks would otherwise let
//    an agent run code without approval);
//  - git runs with hooks disabled, no pager and no terminal prompts;
//  - git options that change what or where git runs (-c, -C, --git-dir,
//    --exec-path, ...), write files elsewhere (--output) or run external
//    programs (--ext-diff, --textconv) are refused;
//  - commands run directly, never through a shell, with a timeout and an
//    output cap.
class ToolRuntime : public QObject {
    Q_OBJECT
public:
    static constexpr qint64 kMaxReadBytes = 256 * 1024;
    static constexpr qint64 kMaxOutputBytes = 64 * 1024;
    static constexpr int kCommandTimeoutMs = 120 * 1000;

    ToolRuntime(Workspace& workspace, ActivityMonitor* monitor, ApprovalQueue* approvals,
        const SafetySwitch* safety, const SpendLedger* ledger, QObject* parent = nullptr);
    ~ToolRuntime() override;

    // The tool definitions for a role's default tools, plus the task tools
    // every agent has (complete_task, block_task), plus send_message and
    // ask_thunderhead when `messaging` is on.
    static QList<ToolSpec> specsFor(const QStringList& roleTools, bool messaging = false);

    // The hallways, for send_message and ask_thunderhead (null: no messaging).
    void setMessageBus(MessageBus* bus);
    bool hasMessaging() const;

    using Done = std::function<void(const ToolOutcome& outcome)>;
    // Runs one tool call. `done` is called exactly once, possibly much later
    // (after an approval or a long command), unless the call is cancelled.
    void run(const ToolContext& context, const ToolCall& call, Done done);

    // Stops everything running or waiting for an agent; their `done`
    // callbacks are called with a "stopped" outcome.
    void cancelAgent(const QString& agentId);

    // Validation helpers, public for tests.
    static bool isInsideGitFolder(const QString& resolvedPath);
    static QString checkGitArguments(const QStringList& args); // empty if fine

private:
    struct Pending;

    void execute(const ToolContext& context, const QString& tool, const QJsonObject& args,
        const ActionRequest& action, Done done);
    void runProcess(const ToolContext& context, const QString& program, const QStringList& args,
        const QString& dir, bool isGit, Done done);
    bool buildAction(const ToolContext& context, const QString& tool, const QJsonObject& args,
        ActionRequest* action, QString* error) const;
    void onDecision(const QString& key, bool approved);
    void finishPending(const QString& key, const ToolOutcome& outcome);

    Workspace& m_workspace;
    QPointer<ActivityMonitor> m_monitor;
    QPointer<ApprovalQueue> m_approvals;
    const SafetySwitch* m_safety;
    const SpendLedger* m_ledger;
    QPointer<MessageBus> m_bus;

    // Calls in flight: waiting for approval, or running a process.
    QHash<QString, std::shared_ptr<Pending>> m_pending; // by key
    std::unique_ptr<QTemporaryDir> m_emptyHooksDir;
};

} // namespace thunderhead::core
