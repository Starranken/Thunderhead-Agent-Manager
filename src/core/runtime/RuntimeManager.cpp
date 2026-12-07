#include "core/runtime/RuntimeManager.h"

#include "core/bus/MessageBus.h"
#include "core/mcp/McpServer.h"
#include "core/model/Workspace.h"
#include "core/providers/ModelCatalog.h"
#include "core/providers/OpenAICompatibleProvider.h"
#include "core/providers/ProviderHealth.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/runtime/AgentRun.h"
#include "core/runtime/ClaudeCodeRun.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/secrets/SecretStore.h"
#include "core/spending/SpendLedger.h"
#include "core/tools/ToolRuntime.h"

#include <QDir>
#include <QFileInfo>

namespace thunderhead::core {

namespace {

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

} // namespace

RuntimeManager::RuntimeManager(Workspace& workspace, const QString& workspaceDir,
    ActivityMonitor* monitor, ApprovalQueue* approvals, SafetySwitch* safety, SpendLedger* ledger,
    const ProviderRegistry* providers, QObject* parent)
    : QObject(parent)
    , m_workspace(workspace)
    , m_workspaceDir(workspaceDir)
    , m_monitor(monitor)
    , m_approvals(approvals)
    , m_safety(safety)
    , m_ledger(ledger)
    , m_providers(providers)
    , m_tools(new ToolRuntime(workspace, monitor, approvals, safety, ledger, this))
{
    m_factory = [](const ProviderConfig& config, QObject* p) -> ChatProvider* {
        return new OpenAICompatibleProvider(config, p);
    };
    if (m_safety) {
        connect(m_safety, &SafetySwitch::pausedChanged, this, [this](bool paused) {
            if (paused)
                stopAll(tr("All agents were paused."));
        });
    }
    // A removed agent or room takes its run with it.
    connect(&m_workspace, &Workspace::entityRemoved, this,
        [this](Workspace::EntityKind kind, const QString& id) {
            if (kind == Workspace::EntityKind::Agent)
                stopAgent(id, tr("The agent was removed."));
        });
}

RuntimeManager::~RuntimeManager()
{
    // Stop quietly: the workspace may already be on its way out.
    const QList<TaskRun*> runs = m_runs.values();
    m_runs.clear();
    for (TaskRun* run : runs) {
        run->disconnect(this);
        run->stop(tr("The workspace was closed."));
        delete run;
    }
}

QString RuntimeManager::runningTask(const QString& agentId) const
{
    TaskRun* run = m_runs.value(agentId);
    return run ? run->taskId() : QString();
}

ChatProvider* RuntimeManager::chatProviderFor(const ProviderConfig& config)
{
    ChatProvider* provider = m_chatProviders.value(config.id);
    if (provider) {
        provider->setConfig(config); // pick up edits from Settings → Providers
        return provider;
    }
    provider = m_factory(config, this);
    if (auto* compatible = qobject_cast<OpenAICompatibleProvider*>(provider))
        compatible->setKeyLoader(ProviderHealth::keyLoaderFrom(m_secrets, config.secretKey()));
    m_chatProviders.insert(config.id, provider);
    return provider;
}

bool RuntimeManager::startTask(const QString& taskId, QString* error)
{
    if (m_safety && m_safety->isPaused())
        return fail(error, tr("All agents are paused. Resume them first."));
    const Task* task = m_workspace.task(taskId);
    if (!task)
        return fail(error, tr("There is no such task."));
    const Agent* agent = m_workspace.agent(task->assigneeId);
    if (!agent)
        return fail(error, tr("\"%1\" is not assigned to an agent.").arg(task->title));
    if (isRunning(agent->id))
        return fail(error, tr("%1 is already working on a task.").arg(agent->name));
    const Room* room = m_workspace.room(task->roomId);
    if (!room || room->location.kind != LocationKind::Local || room->location.path.isEmpty())
        return fail(error,
            tr("Set the project folder for \"%1\" first (right-click the room → Set Project "
               "Folder).")
                .arg(room ? room->name : QString()));
    if (!QFileInfo(room->location.path).isDir())
        return fail(error,
            tr("The project folder %1 does not exist.")
                .arg(QDir::toNativeSeparators(room->location.path)));

    const ProviderConfig* provider
        = m_providers ? m_providers->provider(agent->provider.providerId) : nullptr;
    if (!provider)
        return fail(error,
            tr("%1's provider \"%2\" is not set up (Settings → Providers).")
                .arg(agent->name, agent->provider.providerId));
    if (!provider->enabled)
        return fail(error, tr("The provider %1 is turned off.").arg(provider->displayName));
    if (provider->billing == BillingKind::ApiKey
        && provider->kind != ProviderKind::OpenAICompatible)
        return fail(error,
            tr("Agents on %1 with an API key are not supported yet; use an OpenAI-compatible "
               "provider.")
                .arg(provider->displayName));
    if (provider->billing == BillingKind::ApiKey && !provider->hasStoredKey)
        return fail(error,
            tr("No API key is saved for %1 (Settings → Providers → Set API Key).")
                .arg(provider->displayName));

    RunSetup setup { &m_workspace, m_workspaceDir, m_monitor, m_ledger, agent->id, task->id, m_mcp,
        {}, m_catalog, m_providers, m_approvals, m_safety };
    if (m_bus) {
        // Messages waiting in the room go to whoever starts work there next.
        for (const HallwayEvent& e : m_bus->takeInbox(task->roomId)) {
            const Agent* sender = m_workspace.agent(e.senderId);
            const Room* from = m_workspace.room(e.fromRoomId);
            setup.inbox << tr("From %1 (%2): %3")
                               .arg(e.senderId == Workspace::thunderheadRoomId()
                                       ? tr("the Thunderhead")
                                       : (sender ? sender->name : e.senderId),
                                   from ? from->name : e.fromRoomId, e.text);
        }
    }
    TaskRun* run = nullptr;
    switch (provider->kind) {
    case ProviderKind::ClaudeCode:
        run = new ClaudeCodeRun(setup, *provider, this);
        break;
    case ProviderKind::OpenAICompatible:
        run = new AgentRun(setup, chatProviderFor(*provider), m_tools, this);
        break;
    case ProviderKind::AnthropicApi:
    case ProviderKind::GeminiApi:
        return fail(error, tr("%1 providers arrive after v1.").arg(displayName(provider->kind)));
    }

    // The board shows it as in progress while it runs.
    Task updated = *task;
    updated.status = TaskStatus::InProgress;
    m_workspace.updateTask(updated);

    m_runs.insert(agent->id, run);
    m_startedAt.insert(agent->id, QDateTime::currentDateTimeUtc());
    connect(run, &TaskRun::ended, this, [this, run](RunOutcome outcome, const QString& summary) {
        onRunEnded(run, outcome, summary);
    });
    emit runStarted(agent->id, task->id);
    run->start();
    return true;
}

void RuntimeManager::onRunEnded(TaskRun* run, RunOutcome outcome, const QString& summary)
{
    const QString agentId = run->agentId();
    const QString taskId = run->taskId();
    if (m_runs.value(agentId) == run)
        m_runs.remove(agentId);
    run->deleteLater();
    if (m_ledger) {
        // How the model did, for choosing who does what next time.
        const RunTotals& t = run->totals();
        RunRecord record;
        record.agentId = agentId;
        record.providerId = t.providerId;
        record.model = t.model;
        if (const Agent* agent = m_workspace.agent(agentId))
            record.roleId = agent->roleId;
        if (const Task* task = m_workspace.task(taskId))
            record.roomId = task->roomId;
        record.taskId = taskId;
        switch (outcome) {
        case RunOutcome::Completed:
            record.outcome = QStringLiteral("completed");
            break;
        case RunOutcome::Blocked:
            record.outcome = QStringLiteral("blocked");
            break;
        case RunOutcome::Failed:
            record.outcome = QStringLiteral("failed");
            break;
        case RunOutcome::Stopped:
            record.outcome = QStringLiteral("stopped");
            break;
        }
        record.turns = t.turns;
        record.inputTokens = t.inputTokens;
        record.outputTokens = t.outputTokens;
        record.costUsd = t.costUsd;
        const QDateTime started = m_startedAt.take(agentId);
        record.seconds = started.isValid()
            ? static_cast<int>(started.secsTo(QDateTime::currentDateTimeUtc()))
            : 0;
        m_ledger->recordRun(record);
    }
    if (m_approvals)
        m_approvals->cancelAllFrom(agentId, tr("The agent's run ended."));

    if (const Task* task = m_workspace.task(taskId)) {
        Task updated = *task;
        switch (outcome) {
        case RunOutcome::Completed:
            updated.status = TaskStatus::Done;
            updated.resultSummary = summary;
            break;
        case RunOutcome::Blocked:
        case RunOutcome::Failed:
            updated.status = TaskStatus::Blocked;
            updated.resultSummary = summary;
            break;
        case RunOutcome::Stopped:
            updated.status = TaskStatus::Todo; // ready to try again
            break;
        }
        m_workspace.updateTask(updated);
    }
    emit runEnded(agentId, taskId, outcome, summary);
}

void RuntimeManager::setSecretStore(SecretStore* secrets)
{
    m_secrets = secrets;
    for (ChatProvider* provider : std::as_const(m_chatProviders)) {
        if (auto* compatible = qobject_cast<OpenAICompatibleProvider*>(provider))
            compatible->setKeyLoader(
                ProviderHealth::keyLoaderFrom(m_secrets, provider->config().secretKey()));
    }
}

void RuntimeManager::setModelCatalog(const ModelCatalog* catalog)
{
    m_catalog = catalog;
}

void RuntimeManager::setMcpServer(McpServer* server)
{
    m_mcp = server;
}

void RuntimeManager::setMessageBus(MessageBus* bus)
{
    m_bus = bus;
    m_tools->setMessageBus(bus);
}

void RuntimeManager::stopAgent(const QString& agentId, const QString& why)
{
    if (TaskRun* run = m_runs.value(agentId))
        run->stop(why.isEmpty() ? tr("Stopped by the user.") : why);
}

void RuntimeManager::stopAll(const QString& why)
{
    for (const QString& agentId : m_runs.keys())
        stopAgent(agentId, why);
}

} // namespace thunderhead::core
