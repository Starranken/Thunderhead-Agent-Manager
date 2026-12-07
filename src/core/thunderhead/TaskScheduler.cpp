#include "core/thunderhead/TaskScheduler.h"

#include "core/bus/MessageBus.h"
#include "core/model/Topology.h"
#include "core/model/Workspace.h"
#include "core/providers/ModelCatalog.h"
#include "core/providers/ProviderHealth.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/RuntimeManager.h"
#include "core/safety/PermissionEnforcer.h"

#include <QTimer>

namespace thunderhead::core {

TaskScheduler::TaskScheduler(Workspace& workspace, RuntimeManager* runtime, ProviderHealth* health,
    const ProviderRegistry* providers, const SafetySwitch* safety, MessageBus* bus, QObject* parent)
    : QObject(parent)
    , m_workspace(workspace)
    , m_runtime(runtime)
    , m_health(health)
    , m_providers(providers)
    , m_safety(safety)
    , m_bus(bus)
{
    connect(&m_workspace, &Workspace::entityChanged, this, [this](Workspace::EntityKind kind) {
        if (kind == Workspace::EntityKind::Task)
            schedulePump();
    });
    connect(&m_workspace, &Workspace::entityAdded, this, [this](Workspace::EntityKind kind) {
        if (kind == Workspace::EntityKind::Task)
            schedulePump();
    });
    if (m_runtime)
        connect(m_runtime, &RuntimeManager::runEnded, this, &TaskScheduler::schedulePump);
    if (m_safety)
        connect(m_safety, &SafetySwitch::pausedChanged, this, &TaskScheduler::schedulePump);
    schedulePump(); // chains waiting from before a restart
}

bool TaskScheduler::dependenciesDone(const QString& taskId) const
{
    const Task* task = m_workspace.task(taskId);
    if (!task)
        return false;
    for (const QString& dep : task->dependsOn) {
        const Task* d = m_workspace.task(dep);
        if (d && d->status != TaskStatus::Done)
            return false;
    }
    return true;
}

QStringList TaskScheduler::waitingOn(const QString& taskId) const
{
    QStringList waiting;
    for (const Task& t : m_workspace.tasks()) {
        if (t.startWhenReady && t.status == TaskStatus::Todo && t.dependsOn.contains(taskId))
            waiting << t.id;
    }
    return waiting;
}

bool TaskScheduler::moveAgentTo(const Agent& agent, const QString& roomId, QString* error)
{
    if (agent.roomId == roomId)
        return true;
    if (m_runtime && m_runtime->isRunning(agent.id)) {
        *error = tr("%1 is working on a task; stop it first.").arg(agent.name);
        return false;
    }
    if (roomRoute(m_workspace, agent.roomId, roomId).isEmpty()) {
        *error = tr("There is no open hallway route from %1's room to that room.").arg(agent.name);
        return false;
    }
    const QString from = agent.roomId;
    Agent moved = agent;
    moved.roomId = roomId;
    if (!m_workspace.updateAgent(moved, error))
        return false;
    if (m_bus)
        m_bus->reportTransfer(moved.id, from, roomId);
    return true;
}

void TaskScheduler::startChecked(const QString& taskId, Done done)
{
    const Task* task = m_workspace.task(taskId);
    if (!task)
        return done(false, tr("There is no such task."));
    const Agent* agent = m_workspace.agent(task->assigneeId);
    if (!agent)
        return done(false, tr("\"%1\" is not assigned to an agent.").arg(task->title));
    if (!m_runtime)
        return done(false, tr("Agents cannot run right now."));
    if (m_safety && m_safety->isPaused())
        return done(false, tr("All agents are paused."));
    if (m_runtime->isRunning(agent->id))
        return done(false, tr("%1 is already working on a task.").arg(agent->name));
    QString error;
    if (!moveAgentTo(*agent, task->roomId, &error))
        return done(false, error);

    const ProviderConfig* provider
        = m_providers ? m_providers->provider(agent->provider.providerId) : nullptr;
    const QString agentId = agent->id;
    auto start = [this, taskId, done] {
        const Task* t = m_workspace.task(taskId);
        if (!t)
            return done(false, tr("The task was removed."));
        if (t->startWhenReady) {
            Task updated = *t;
            updated.startWhenReady = false;
            m_workspace.updateTask(updated);
        }
        QString why;
        if (!m_runtime || !m_runtime->startTask(taskId, &why))
            return done(false, why.isEmpty() ? tr("Agents cannot run right now.") : why);
        const Agent* a = m_workspace.agent(m_workspace.task(taskId)->assigneeId);
        done(true,
            tr("%1 started on \"%2\".")
                .arg(a ? a->name : QString(), m_workspace.task(taskId)->title));
    };
    if (!m_health || !provider || provider->kind != ProviderKind::OpenAICompatible) {
        start();
        return;
    }

    // Check the server first: a dead or loading server is a clear message,
    // not a failed run.
    const bool local = provider->billing != BillingKind::ApiKey;
    const QString model = ModelCatalog::effectiveModel(*provider, agent->provider.model);
    const QString providerName = provider->displayName;
    QPointer<TaskScheduler> self(this);
    m_health->check(provider->id, false,
        [self, start, done, local, model, providerName, agentId](const ProviderStatus& status) {
            if (!self)
                return;
            QString problem;
            switch (status.state) {
            case ProviderStatus::State::Unreachable:
            case ProviderStatus::State::KeyRefused:
                problem = status.detail;
                break;
            case ProviderStatus::State::Loading:
            case ProviderStatus::State::Error:
                if (local)
                    problem = status.detail;
                break;
            case ProviderStatus::State::Reachable:
                if (local)
                    problem = ProviderHealth::problemFor(status, providerName, model);
                break;
            case ProviderStatus::State::Unknown:
                break;
            }
            if (!problem.isEmpty()) {
                const Agent* a = self->m_workspace.agent(agentId);
                done(false, tr("%1 did not start: %2").arg(a ? a->name : agentId, problem));
                return;
            }
            start();
        });
}

void TaskScheduler::schedulePump()
{
    if (m_pumpQueued)
        return;
    m_pumpQueued = true;
    QTimer::singleShot(0, this, &TaskScheduler::pump);
}

void TaskScheduler::pump()
{
    m_pumpQueued = false;
    if (!m_runtime || (m_safety && m_safety->isPaused()))
        return;
    QSet<QString> agentsClaimed;
    for (const Task& t : m_workspace.tasks()) {
        if (!t.startWhenReady || t.status != TaskStatus::Todo || t.assigneeId.isEmpty()
            || m_starting.contains(t.id) || !dependenciesDone(t.id))
            continue;
        if (m_runtime->isRunning(t.assigneeId) || agentsClaimed.contains(t.assigneeId))
            continue; // after its current task
        agentsClaimed.insert(t.assigneeId);
        const QString id = t.id;
        m_starting.insert(id);
        QPointer<TaskScheduler> self(this);
        startChecked(id, [self, id](bool started, const QString& message) {
            if (!self)
                return;
            self->m_starting.remove(id);
            if (started) {
                emit self->autoStarted(id);
                return;
            }
            const Task* task = self->m_workspace.task(id);
            if (!task)
                return;
            // Blocked, with the reason, so the chain does not retry forever.
            Task blocked = *task;
            blocked.startWhenReady = false;
            blocked.status = TaskStatus::Blocked;
            blocked.resultSummary = message;
            self->m_workspace.updateTask(blocked);
            emit self->chainStartFailed(id, message);
        });
    }
}

} // namespace thunderhead::core
