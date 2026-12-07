#include "core/runtime/AgentRun.h"

#include "core/model/Workspace.h"
#include "core/providers/ChatProvider.h"
#include "core/providers/ModelCatalog.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/spending/SpendLedger.h"
#include "core/tools/ToolRuntime.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace thunderhead::core {

AgentRun::AgentRun(
    const RunSetup& setup, ChatProvider* provider, ToolRuntime* tools, QObject* parent)
    : TaskRun(setup, parent)
    , m_provider(provider)
    , m_tools(tools)
    , m_lines([this](const QString& line) { output(line); })
{
}

AgentRun::~AgentRun()
{
    if (m_call)
        m_call->cancel();
}

void AgentRun::start()
{
    const Workspace& ws = *setup().workspace;
    const Agent* agent = ws.agent(agentId());
    const Task* task = ws.task(taskId());
    const Room* room = task ? ws.room(task->roomId) : nullptr;
    if (!agent || !task || !room || !m_provider || !m_tools) {
        end(RunOutcome::Failed, tr("The agent, task or provider is missing."));
        return;
    }
    m_roomId = room->id;
    m_workingDir = room->location.path;
    m_model = agent->provider.model;
    m_totals.providerId = m_provider->config().id;
    m_totals.model = ModelCatalog::effectiveModel(m_provider->config(), m_model);
    const Role* role = ws.role(agent->roleId);
    m_specs = ToolRuntime::specsFor(
        role ? role->defaultTools : QStringList(), m_tools && m_tools->hasMessaging());

    m_messages << ChatMessage::system(TaskPrompt::system(
        ws, setup().workspaceDir, *agent, *room, false, m_tools && m_tools->hasMessaging()));
    m_messages << ChatMessage::user(TaskPrompt::task(*task, setup().inbox));
    output(tr("— Starting \"%1\" with %2").arg(task->title, m_provider->config().displayName));
    nextTurn();
}

void AgentRun::halt()
{
    m_lines.flush();
    if (!m_approvalId.isEmpty() && setup().approvals)
        setup().approvals->cancel(m_approvalId, tr("The run ended."));
    m_approvalId.clear();
    if (m_call)
        m_call->cancel();
    if (m_tools)
        m_tools->cancelAgent(agentId());
}

void AgentRun::nextTurn()
{
    if (hasEnded())
        return;
    if (m_turns >= kMaxTurns) {
        end(RunOutcome::Blocked, tr("Stopped after %1 turns without finishing.").arg(kMaxTurns));
        return;
    }
    ++m_turns;
    m_totals.turns = m_turns;

    ChatRequest request;
    request.model = m_model;
    request.messages = m_messages;
    request.tools = m_specs;
    m_lastInputEstimate = approxTokens(request);

    QPointer<AgentRun> self(this);
    whenSpendingAllowed(request, [self, request] {
        if (!self || self->hasEnded())
            return;
        self->send(request);
    });
}

qint64 AgentRun::approxTokens(const ChatRequest& request)
{
    // About four characters per token: good enough to estimate a price.
    qsizetype chars = 0;
    for (const ChatMessage& m : request.messages) {
        chars += m.content.size();
        for (const ToolCall& c : m.toolCalls)
            chars += c.name.size() + c.argumentsJson.size();
    }
    for (const ToolSpec& t : request.tools)
        chars += t.name.size() + t.description.size()
            + QJsonDocument(t.parameters).toJson(QJsonDocument::Compact).size();
    return chars / 4 + 1;
}

void AgentRun::askThen(
    const ActionRequest& action, const QString& reason, std::function<void(bool approved)> then)
{
    ApprovalQueue* approvals = setup().approvals;
    if (!approvals) {
        end(RunOutcome::Blocked,
            tr("This needs your approval, which is not available: %1").arg(reason));
        return;
    }
    setState(static_cast<int>(AgentState::WaitingApproval), action.describe());
    m_approvalId = approvals->submit(action, reason);
    QPointer<AgentRun> self(this);
    auto decide = [self, then](bool approved) {
        if (!self || self->hasEnded())
            return;
        self->m_approvalId.clear();
        self->setState(static_cast<int>(AgentState::Thinking));
        then(approved);
    };
    const QString id = m_approvalId;
    connect(approvals, &ApprovalQueue::decided, this,
        [id, decide](const QString& decidedId, bool approved) {
            if (decidedId == id)
                decide(approved);
        });
    if (const ApprovalRequest* r = approvals->request(id);
        r && r->status != ApprovalRequest::Status::Pending)
        decide(r->status == ApprovalRequest::Status::Approved);
}

void AgentRun::whenSpendingAllowed(const ChatRequest& request, std::function<void()> go)
{
    const ProviderConfig& provider = m_provider->config();
    if (provider.billing != BillingKind::ApiKey) {
        go();
        return;
    }
    const Workspace& ws = *setup().workspace;
    const Agent* agent = ws.agent(agentId());
    const QString name = agent ? agent->name : agentId();
    const QString model = ModelCatalog::effectiveModel(provider, request.model);

    ActionRequest action;
    action.agentId = agentId();
    action.kind = ActionKind::Spend;
    action.providerId = provider.id;

    bool priced = false;
    if (setup().catalog)
        setup().catalog->costUsd(provider, model, 0, 0, &priced);
    if (!priced) {
        if (m_unpricedApproved) {
            go();
            return;
        }
        action.summary = tr("Let %1 use %2 at %3 for this task. Its price is not set "
                            "(Settings → Models), so its spending cannot be counted.")
                             .arg(name, model, provider.displayName);
        askThen(action, tr("A paid model without a price cannot be held to a budget."),
            [this, go, model](bool approved) {
                if (!approved) {
                    end(RunOutcome::Blocked,
                        tr("You did not approve using %1 without a price.").arg(model));
                    return;
                }
                m_unpricedApproved = true;
                go();
            });
        return;
    }

    // The next call's likely cost: its input, plus a typical reply.
    action.costUsd = setup().catalog->costUsd(
        provider, model, approxTokens(request), qMin<qint64>(request.maxTokens, 2000));
    action.summary = tr("%1: a call to %2 at %3 (about $%4)")
                         .arg(name, model, provider.displayName)
                         .arg(action.costUsd, 0, 'f', 4);
    const PermissionEnforcer enforcer(ws, setup().safety, setup().ledger, setup().providers);
    const Decision decision = enforcer.check(action);
    switch (decision.verdict) {
    case Verdict::Allow:
        go();
        return;
    case Verdict::Deny:
        end(RunOutcome::Failed, decision.reason);
        return;
    case Verdict::NeedsApproval:
        break;
    }
    askThen(action, decision.reason, [this, go](bool approved) {
        if (!approved) {
            end(RunOutcome::Blocked, tr("You did not approve more spending."));
            return;
        }
        go();
    });
}

void AgentRun::send(const ChatRequest& request)
{
    setState(static_cast<int>(AgentState::Thinking));
    m_call = m_provider->chat(request);
    connect(m_call, &ChatCall::queued, this, [this] {
        setState(static_cast<int>(AgentState::Queued),
            tr("Waiting for %1").arg(m_provider->config().displayName));
    });
    connect(m_call, &ChatCall::started, this,
        [this] { setState(static_cast<int>(AgentState::Thinking)); });
    connect(
        m_call, &ChatCall::textDelta, this, [this](const QString& text) { m_lines.append(text); });
    connect(m_call, &ChatCall::finished, this, &AgentRun::onReply);
    connect(m_call, &ChatCall::failed, this, [this](const QString& error) {
        if (!hasEnded())
            end(RunOutcome::Failed, error);
    });
}

void AgentRun::recordUsage(const ChatResult& result)
{
    if (!m_provider)
        return;
    const ProviderConfig& provider = m_provider->config();
    UsageRecord usage;
    usage.providerId = provider.id;
    usage.agentId = agentId();
    usage.roomId = m_roomId;
    usage.model = ModelCatalog::effectiveModel(provider, m_model);
    usage.billing = provider.billing;
    usage.inputTokens = result.usage.inputTokens;
    usage.outputTokens = result.usage.outputTokens;
    if (!result.usage.reported) {
        // Estimated, so budgets still count something.
        qsizetype replyChars = result.text.size();
        for (const ToolCall& c : result.toolCalls)
            replyChars += c.name.size() + c.argumentsJson.size();
        usage.inputTokens = m_lastInputEstimate;
        usage.outputTokens = replyChars / 4 + 1;
        usage.note = tr("token counts estimated (not reported by the server)");
    }
    bool priced = true;
    if (setup().catalog)
        usage.costUsd = setup().catalog->costUsd(
            provider, usage.model, usage.inputTokens, usage.outputTokens, &priced);
    if (!priced)
        usage.note = tr("price not set in Settings → Models");
    m_totals.inputTokens += usage.inputTokens;
    m_totals.outputTokens += usage.outputTokens;
    m_totals.costUsd += usage.costUsd;
    if (setup().ledger)
        setup().ledger->record(usage);
}

void AgentRun::onReply(const ChatResult& result)
{
    m_call = nullptr;
    if (hasEnded())
        return;
    m_lines.flush();
    recordUsage(result);

    ChatMessage reply;
    reply.role = ChatMessage::Role::Assistant;
    reply.content = result.text;
    reply.toolCalls = result.toolCalls;
    m_messages << reply;

    if (result.toolCalls.isEmpty()) {
        if (result.finishReason == QLatin1String("length")) {
            end(RunOutcome::Blocked, tr("The model's reply was cut off (too long)."));
            return;
        }
        // The model answered in words only. Remind it how to finish.
        if (m_nudges < kMaxNudges) {
            ++m_nudges;
            m_messages << ChatMessage::user(tr(
                "Use your tools to do the task. When it is done call complete_task; if you cannot "
                "finish, call block_task."));
            nextTurn();
            return;
        }
        end(RunOutcome::Blocked, tr("The agent stopped without calling complete_task."));
        return;
    }
    m_pendingCalls = result.toolCalls;
    runToolAt(0);
}

QString AgentRun::describeCall(const ToolCall& call) const
{
    const QJsonObject args = QJsonDocument::fromJson(call.argumentsJson.toUtf8()).object();
    QString detail;
    if (args.contains(QStringLiteral("path")))
        detail = args.value(QStringLiteral("path")).toString();
    else if (args.contains(QStringLiteral("program")))
        detail = args.value(QStringLiteral("program")).toString();
    else if (args.contains(QStringLiteral("action")))
        detail = args.value(QStringLiteral("action")).toString();
    return detail.isEmpty() ? call.name : QStringLiteral("%1 %2").arg(call.name, detail);
}

void AgentRun::runToolAt(int index)
{
    if (hasEnded())
        return;
    if (index >= m_pendingCalls.size()) {
        nextTurn();
        return;
    }
    const ToolCall call = m_pendingCalls.at(index);
    const QString what = describeCall(call);
    setState(static_cast<int>(AgentState::Working), what);
    output(QStringLiteral("▶ %1").arg(what));

    ToolContext context { agentId(), m_roomId, taskId(), m_workingDir };
    QPointer<AgentRun> self(this);
    m_tools->run(context, call, [self, index, call](const ToolOutcome& outcome) {
        if (!self || self->hasEnded())
            return;
        // A short echo for people; the model gets the full result.
        const QString firstLine = outcome.output.section(QLatin1Char('\n'), 0, 0).left(160);
        self->output(QStringLiteral("  %1 %2").arg(
            outcome.ok ? QStringLiteral("✓") : QStringLiteral("✗"), firstLine));
        self->m_messages << ChatMessage::toolResult(call.id, outcome.output);
        if (outcome.endsTask) {
            self->end(outcome.taskCompleted ? RunOutcome::Completed : RunOutcome::Blocked,
                outcome.summary);
            return;
        }
        self->runToolAt(index + 1);
    });
}

} // namespace thunderhead::core
