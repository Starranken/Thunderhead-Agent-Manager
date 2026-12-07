#pragma once

#include <QObject>
#include <QPointer>
#include <QSet>

#include <functional>

namespace thunderhead::core {

class MessageBus;
class ProviderHealth;
class ProviderRegistry;
class RuntimeManager;
class SafetySwitch;
class Workspace;
struct Agent;

// Starts tasks the careful way, and runs chains without the Thunderhead.
//
// Before an agent starts, its provider is checked (ProviderHealth): a local
// model server that does not answer, is still loading, or lacks the agent's
// model stops the start with a clear reason, instead of a failed run. Paid
// services are only held back when they cannot be reached or refuse the key.
//
// A task marked startWhenReady starts by itself once every task it depends
// on is done and its agent is free, so a chain (write → test → review) runs
// without waking the Thunderhead between steps. Nothing starts while paused.
class TaskScheduler : public QObject {
    Q_OBJECT
public:
    TaskScheduler(Workspace& workspace, RuntimeManager* runtime, ProviderHealth* health,
        const ProviderRegistry* providers, const SafetySwitch* safety, MessageBus* bus,
        QObject* parent = nullptr);

    using Done = std::function<void(bool started, const QString& message)>;
    // Walks the task's assignee to its room if needed, checks its provider,
    // then starts it. `done` says what happened (possibly later).
    void startChecked(const QString& taskId, Done done);

    // Moves an idle agent along open hallways. False (and why) if it cannot.
    bool moveAgentTo(const Agent& agent, const QString& roomId, QString* error);

    // Whether every task `taskId` depends on is done.
    bool dependenciesDone(const QString& taskId) const;
    // Tasks waiting to start by themselves after `taskId`.
    QStringList waitingOn(const QString& taskId) const;

signals:
    void autoStarted(const QString& taskId);
    // A chained task could not start; it is now blocked with `reason`.
    void chainStartFailed(const QString& taskId, const QString& reason);

private:
    void schedulePump();
    void pump();

    Workspace& m_workspace;
    QPointer<RuntimeManager> m_runtime;
    QPointer<ProviderHealth> m_health;
    const ProviderRegistry* m_providers;
    const SafetySwitch* m_safety;
    QPointer<MessageBus> m_bus;
    QSet<QString> m_starting; // tasks being checked right now
    bool m_pumpQueued = false;
};

} // namespace thunderhead::core
