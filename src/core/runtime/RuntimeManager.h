#pragma once

#include "core/runtime/TaskRun.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPointer>

#include <functional>

namespace thunderhead::core {

class ActivityMonitor;
class ApprovalQueue;
class ChatProvider;
class McpServer;
class MessageBus;
class ModelCatalog;
class ProviderRegistry;
class SecretStore;
class SafetySwitch;
class SpendLedger;
class ToolRuntime;
class Workspace;
struct ProviderConfig;

// Starts and stops agents working on tasks, one task per agent at a time,
// and keeps the board in step: a running task is "in progress"; it becomes
// "done" or "blocked" (with the agent's summary) when the run ends, and goes
// back to "to do" if the run is stopped. Pausing stops every run.
class RuntimeManager : public QObject {
    Q_OBJECT
public:
    RuntimeManager(Workspace& workspace, const QString& workspaceDir, ActivityMonitor* monitor,
        ApprovalQueue* approvals, SafetySwitch* safety, SpendLedger* ledger,
        const ProviderRegistry* providers, QObject* parent = nullptr);
    ~RuntimeManager() override;

    // Starts the task's assignee on it. Returns false (and why) if it cannot.
    bool startTask(const QString& taskId, QString* error = nullptr);
    void stopAgent(const QString& agentId, const QString& why = {});
    void stopAll(const QString& why = {});

    bool isRunning(const QString& agentId) const { return m_runs.contains(agentId); }
    QString runningTask(const QString& agentId) const;
    int runningCount() const { return static_cast<int>(m_runs.size()); }

    // Tests replace how chat providers are made (to point at a fake server).
    using ProviderFactory = std::function<ChatProvider*(const ProviderConfig&, QObject* parent)>;
    void setProviderFactory(ProviderFactory factory) { m_factory = std::move(factory); }
    ToolRuntime* toolRuntime() const { return m_tools; }

    // Set by the Thunderhead: the MCP server Claude Code agents ask through,
    // and the bus for messages (handed to agents when they start a task).
    void setMcpServer(McpServer* server);
    void setMessageBus(MessageBus* bus);
    // API keys (read when a paid provider is first used) and model prices.
    void setSecretStore(SecretStore* secrets);
    void setModelCatalog(const ModelCatalog* catalog);

signals:
    void runStarted(const QString& agentId, const QString& taskId);
    void runEnded(const QString& agentId, const QString& taskId,
        thunderhead::core::RunOutcome outcome, const QString& summary);

private:
    ChatProvider* chatProviderFor(const ProviderConfig& config);
    void onRunEnded(TaskRun* run, RunOutcome outcome, const QString& summary);

    Workspace& m_workspace;
    QString m_workspaceDir;
    QPointer<ActivityMonitor> m_monitor;
    QPointer<ApprovalQueue> m_approvals;
    QPointer<SafetySwitch> m_safety;
    QPointer<SpendLedger> m_ledger;
    const ProviderRegistry* m_providers;
    ToolRuntime* m_tools = nullptr;
    ProviderFactory m_factory;
    QHash<QString, ChatProvider*> m_chatProviders; // by provider id
    QHash<QString, TaskRun*> m_runs; // by agent id
    QPointer<McpServer> m_mcp;
    QPointer<MessageBus> m_bus;
    QPointer<SecretStore> m_secrets;
    QPointer<const ModelCatalog> m_catalog;
    QHash<QString, QDateTime> m_startedAt; // by agent id
};

} // namespace thunderhead::core
