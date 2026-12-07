#include "core/runtime/AgentRun.h"

#include "core/model/Workspace.h"
#include "core/providers/ChatProvider.h"
#include "core/runtime/ActivityMonitor.h"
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

    ChatRequest request;
    request.model = m_model;
    request.messages = m_messages;
    request.tools = m_specs;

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

void AgentRun::recordUsage(const ChatResult& result) const
{
    if (!setup().ledger || !m_provider)
        return;
    UsageRecord usage;
    usage.providerId = m_provider->config().id;
    usage.agentId = agentId();
    usage.roomId = m_roomId;
    usage.model = result.model.isEmpty() ? m_model : result.model;
    usage.billing = m_provider->config().billing;
    usage.inputTokens = result.usage.inputTokens;
    usage.outputTokens = result.usage.outputTokens;
    usage.costUsd = 0.0; // local and subscription providers; API-key pricing arrives after v1
    if (!result.usage.reported)
        usage.note = tr("token counts not reported by the server");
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
