#include "core/thunderhead/ManagementTools.h"

#include "core/bus/MessageBus.h"
#include "core/mcp/McpServer.h"
#include "core/memory/ProjectMemory.h"
#include "core/model/Topology.h"
#include "core/model/Workspace.h"
#include "core/persistence/WorkspaceStore.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/runtime/RuntimeManager.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/spending/SpendLedger.h"
#include "core/thunderhead/PermissionBridge.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

namespace thunderhead::core {

namespace {

QJsonObject schema(const QJsonObject& properties, const QStringList& required = {})
{
    QJsonObject s { { QStringLiteral("type"), QStringLiteral("object") },
        { QStringLiteral("properties"), properties } };
    if (!required.isEmpty())
        s.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    return s;
}

QJsonObject text(const QString& description)
{
    return { { QStringLiteral("type"), QStringLiteral("string") },
        { QStringLiteral("description"), description } };
}

QJsonObject list(const QString& description)
{
    return { { QStringLiteral("type"), QStringLiteral("array") },
        { QStringLiteral("items"),
            QJsonObject { { QStringLiteral("type"), QStringLiteral("string") } } },
        { QStringLiteral("description"), description } };
}

QJsonObject flag(const QString& description)
{
    return { { QStringLiteral("type"), QStringLiteral("boolean") },
        { QStringLiteral("description"), description } };
}

QJsonObject number(const QString& description)
{
    return { { QStringLiteral("type"), QStringLiteral("number") },
        { QStringLiteral("description"), description } };
}

QStringList stringList(const QJsonValue& value)
{
    QStringList result;
    for (const QJsonValue& v : value.toArray()) {
        const QString s = v.toString().trimmed();
        if (!s.isEmpty() && !result.contains(s))
            result << s;
    }
    return result;
}

QString compact(const QJsonObject& object)
{
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString arg(McpCall* call, const char* key)
{
    return call->arguments().value(QLatin1String(key)).toString().trimmed();
}

QString thunderheadId()
{
    return Workspace::thunderheadRoomId();
}

QJsonObject profileJson(const PermissionProfile& p)
{
    return {
        { QStringLiteral("commands"), QJsonArray::fromStringList(p.allowedCommands) },
        { QStringLiteral("git_actions"), QJsonArray::fromStringList(p.gitActions) },
        { QStringLiteral("folders"), QJsonArray::fromStringList(p.allowedPaths) },
        { QStringLiteral("hosts"), QJsonArray::fromStringList(p.allowedHosts) },
        { QStringLiteral("daily_spend_limit_usd"), p.spendLimitUsd },
    };
}

} // namespace

ManagementTools::ManagementTools(const ThunderheadContext& context, QObject* parent)
    : QObject(parent)
    , m_ctx(context)
    , m_bridge(new PermissionBridge(*context.workspace, context.approvals, context.safety,
          context.ledger, context.monitor, this))
{
}

ManagementTools::~ManagementTools() = default;

void ManagementTools::registerOn(McpServer& server)
{
    auto add = [this, &server](const char* name, const QString& description,
                   const QJsonObject& inputSchema, Handler handler,
                   McpAudience audience = McpAudience::Thunderhead) {
        McpTool tool;
        tool.name = QString::fromLatin1(name);
        tool.description = description;
        tool.inputSchema = inputSchema;
        tool.audience = audience;
        QPointer<ManagementTools> self(this);
        tool.handler = [self, handler](McpCall* call) {
            if (self)
                (self->*handler)(call);
            else
                call->fail(QStringLiteral("The workspace was closed."));
        };
        server.addTool(tool);
    };
    const QString statuses = QStringLiteral("backlog, todo, in_progress, review, done or blocked");

    add("list_workspace",
        tr("Everything in the workspace: rooms (projects) with their goals, folders, hallways and "
           "boards; agents with role, provider, room, state and permissions; roles; providers; and "
           "recent hallway messages. Call it first when you need ids."),
        schema({}), &ManagementTools::listWorkspace);
    add("read_project_memory",
        tr("Read a project's memory: its goal, current state, recent work, "
           "next steps and decisions."),
        schema({ { QStringLiteral("room"), text(tr("Room id or name")) } },
            { QStringLiteral("room") }),
        &ManagementTools::readMemory);
    add("update_project_memory",
        tr("Replace a project's memory (Markdown, at most 8 KB). Keep the sections: Goal, Current "
           "state, Done (recent), Next, Decisions & constraints. Condense old entries rather than "
           "dropping decisions."),
        schema({ { QStringLiteral("room"), text(tr("Room id or name")) },
                   { QStringLiteral("content"), text(tr("The complete new memory")) } },
            { QStringLiteral("room"), QStringLiteral("content") }),
        &ManagementTools::updateMemory);
    add("create_task",
        tr("Add a task to a project's board (status todo). Write the description so "
           "an agent can do it without asking: what to make, where, how to check "
           "it."),
        schema({ { QStringLiteral("room"), text(tr("Room id or name")) },
                   { QStringLiteral("title"), text(tr("Short title")) },
                   { QStringLiteral("description"), text(tr("What exactly to do")) },
                   { QStringLiteral("assignee"), text(tr("Agent id or name (optional)")) } },
            { QStringLiteral("room"), QStringLiteral("title") }),
        &ManagementTools::createTask);
    add("update_task",
        tr("Change a task's title, description, status (%1), assignee or result. A task an agent "
           "is working on cannot change status or assignee until it stops.")
            .arg(statuses),
        schema({ { QStringLiteral("task"), text(tr("Task id")) },
                   { QStringLiteral("title"), text(tr("New title")) },
                   { QStringLiteral("description"), text(tr("New description")) },
                   { QStringLiteral("status"), text(statuses) },
                   { QStringLiteral("assignee"), text(tr("Agent id or name; empty to unassign")) },
                   { QStringLiteral("result"), text(tr("Result summary")) } },
            { QStringLiteral("task") }),
        &ManagementTools::updateTask);
    add("assign_task",
        tr("Give a task to an agent and (by default) start it working. The agent walks to the "
           "task's room first if it is elsewhere. You are told when the task finishes or is "
           "blocked; do not poll."),
        schema({ { QStringLiteral("task"), text(tr("Task id")) },
                   { QStringLiteral("agent"), text(tr("Agent id or name")) },
                   { QStringLiteral("start"), flag(tr("Start now (default true)")) } },
            { QStringLiteral("task"), QStringLiteral("agent") }),
        &ManagementTools::assignTask);
    add("stop_agent", tr("Stop an agent's current task; the task goes back to todo."),
        schema({ { QStringLiteral("agent"), text(tr("Agent id or name")) },
                   { QStringLiteral("reason"), text(tr("Why")) } },
            { QStringLiteral("agent") }),
        &ManagementTools::stopAgent);
    add("move_agent", tr("Send an idle agent down the hallways to another room (its team)."),
        schema({ { QStringLiteral("agent"), text(tr("Agent id or name")) },
                   { QStringLiteral("room"), text(tr("Room id or name")) } },
            { QStringLiteral("agent"), QStringLiteral("room") }),
        &ManagementTools::moveAgent);
    add("create_agent",
        tr("Add an agent to a project's team. Roles: coder, tester, reviewer, researcher. "
           "Providers: see list_workspace (local ones cost nothing). Commands it may run without "
           "asking and git actions are optional; giving them asks the user."),
        schema({ { QStringLiteral("room"), text(tr("Room id or name")) },
                   { QStringLiteral("name"), text(tr("A short name")) },
                   { QStringLiteral("role"), text(tr("Role id")) },
                   { QStringLiteral("provider"), text(tr("Provider id, e.g. ollama")) },
                   { QStringLiteral("model"), text(tr("Model; empty for the provider default")) },
                   { QStringLiteral("commands"), list(tr("Programs it may run, e.g. pytest")) },
                   { QStringLiteral("git_actions"), list(tr("e.g. status, diff, add, commit")) } },
            { QStringLiteral("room"), QStringLiteral("name"), QStringLiteral("role"),
                QStringLiteral("provider") }),
        &ManagementTools::createAgent);
    add("set_agent_permissions",
        tr("Set what an agent may do without asking. Lists you give replace the current ones; "
           "lists you leave out stay. Anything wider than before is put to the user first."),
        schema(
            { { QStringLiteral("agent"), text(tr("Agent id or name")) },
                { QStringLiteral("commands"), list(tr("Programs, e.g. python, pytest")) },
                { QStringLiteral("git_actions"), list(tr("Local git actions")) },
                { QStringLiteral("folders"), list(tr("Extra folders besides the project folder")) },
                { QStringLiteral("hosts"), list(tr("Network hosts")) },
                { QStringLiteral("daily_spend_limit_usd"), number(tr("Paid usage per day")) } },
            { QStringLiteral("agent") }),
        &ManagementTools::setPermissions);
    add("create_team",
        tr("Create a new project room (a new team), connected by a hallway. Always asks the user. "
           "Then add agents with create_agent."),
        schema({ { QStringLiteral("name"), text(tr("Project name")) },
                   { QStringLiteral("goal"), text(tr("The project's goal in a sentence or two")) },
                   { QStringLiteral("folder"),
                       text(tr("Absolute path of the project folder (created if missing)")) },
                   { QStringLiteral("connect_to"),
                       text(tr("Room to connect it to; default the Thunderhead's room")) } },
            { QStringLiteral("name"), QStringLiteral("goal") }),
        &ManagementTools::createTeam);
    add("update_project", tr("Rename a project room or change its goal."),
        schema({ { QStringLiteral("room"), text(tr("Room id or name")) },
                   { QStringLiteral("name"), text(tr("New name")) },
                   { QStringLiteral("goal"), text(tr("New goal")) } },
            { QStringLiteral("room") }),
        &ManagementTools::updateProject);
    add("set_project_folder",
        tr("Set the folder a project's agents work in (absolute path; created if missing). Asks "
           "the user, since it gives agents access to that folder."),
        schema({ { QStringLiteral("room"), text(tr("Room id or name")) },
                   { QStringLiteral("folder"), text(tr("Absolute path")) } },
            { QStringLiteral("room"), QStringLiteral("folder") }),
        &ManagementTools::setProjectFolder);
    add(kSendMessageTool,
        tr("Send a message along the hallways to another room. Agents there see it when they "
           "start their next task."),
        schema({ { QStringLiteral("to_room"), text(tr("Room id or name")) },
                   { QStringLiteral("text"), text(tr("The message")) } },
            { QStringLiteral("to_room"), QStringLiteral("text") }),
        &ManagementTools::sendMessage, McpAudience::Both);
    add(kAskTool,
        tr("Ask the Thunderhead (your manager) a question or tell it something it must know. "
           "It answers later, through your project's board or a message."),
        schema({ { QStringLiteral("question"), text(tr("What you need")) } },
            { QStringLiteral("question") }),
        &ManagementTools::askThunderhead, McpAudience::Worker);
    add("veto_message",
        tr("Block a hallway message between teams before anyone reads it (ids are in the "
           "digest)."),
        schema({ { QStringLiteral("message"), text(tr("Message id")) },
                   { QStringLiteral("reason"), text(tr("Why")) } },
            { QStringLiteral("message"), QStringLiteral("reason") }),
        &ManagementTools::vetoMessage);
    add("request_approval",
        tr("Ask the user to approve a real-world action (spending money, using an outside "
           "service, publishing, contacting people) before anyone does it. Waits for the answer."),
        schema({ { QStringLiteral("action"), text(tr("What would be done, specifically")) },
                   { QStringLiteral("reason"), text(tr("Why it is needed")) } },
            { QStringLiteral("action"), QStringLiteral("reason") }),
        &ManagementTools::requestApproval);
    add("report_to_user", tr("Post a short status update in the user's chat."),
        schema({ { QStringLiteral("text"), text(tr("The update")) } }, { QStringLiteral("text") }),
        &ManagementTools::reportToUser);

    McpTool approve;
    approve.name = QString::fromLatin1(kApproveTool);
    approve.description = tr("Permission prompts from Claude Code (used by the app, not called "
                             "directly).");
    approve.inputSchema
        = schema({ { QStringLiteral("tool_name"), text(tr("The tool")) },
                     { QStringLiteral("input"),
                         QJsonObject { { QStringLiteral("type"), QStringLiteral("object") } } },
                     { QStringLiteral("tool_use_id"), text(tr("Its id")) } },
            { QStringLiteral("tool_name") });
    approve.audience = McpAudience::Worker; // the Thunderhead never asks (dontAsk)
    QPointer<PermissionBridge> bridge(m_bridge);
    approve.handler = [bridge](McpCall* call) {
        if (bridge)
            bridge->handle(call);
        else
            call->finish(PermissionBridge::denyAnswer(QStringLiteral("The workspace was closed.")));
    };
    server.addTool(approve);
}

// ------------------------------------------------------------------ Lookups

const Room* ManagementTools::findRoom(const QString& key) const
{
    const Workspace& ws = *m_ctx.workspace;
    if (const Room* r = ws.room(key))
        return r;
    const Room* found = nullptr;
    for (const Room& r : ws.rooms()) {
        if (r.name.compare(key, Qt::CaseInsensitive) == 0) {
            if (found)
                return nullptr; // ambiguous
            found = &r;
        }
    }
    return found;
}

const Agent* ManagementTools::findAgent(const QString& key) const
{
    const Workspace& ws = *m_ctx.workspace;
    if (const Agent* a = ws.agent(key))
        return a;
    const Agent* found = nullptr;
    for (const Agent& a : ws.agents()) {
        if (a.name.compare(key, Qt::CaseInsensitive) == 0) {
            if (found)
                return nullptr;
            found = &a;
        }
    }
    return found;
}

const Task* ManagementTools::findTask(const QString& key) const
{
    const Workspace& ws = *m_ctx.workspace;
    if (const Task* t = ws.task(key))
        return t;
    const Task* found = nullptr;
    for (const Task& t : ws.tasks()) {
        if (key.size() >= 6 && t.id.startsWith(key)) {
            if (found)
                return nullptr;
            found = &t;
        }
    }
    return found;
}

bool ManagementTools::refuseIfPaused(McpCall* call) const
{
    if (m_ctx.safety && m_ctx.safety->isPaused()) {
        call->fail(tr("The user has paused all agents. Wait until they resume."));
        return true;
    }
    return false;
}

bool ManagementTools::moveAgentTo(const Agent& agent, const QString& roomId, QString* error)
{
    if (agent.roomId == roomId)
        return true;
    if (m_ctx.runtime && m_ctx.runtime->isRunning(agent.id)) {
        *error = tr("%1 is working on a task; stop it first.").arg(agent.name);
        return false;
    }
    if (roomRoute(*m_ctx.workspace, agent.roomId, roomId).isEmpty()) {
        *error = tr("There is no open hallway route from %1's room to that room.").arg(agent.name);
        return false;
    }
    const QString from = agent.roomId;
    Agent moved = agent;
    moved.roomId = roomId;
    if (!m_ctx.workspace->updateAgent(moved, error))
        return false;
    if (m_ctx.bus)
        m_ctx.bus->reportTransfer(moved.id, from, roomId);
    return true;
}

void ManagementTools::askUser(McpCall* call, ActionRequest action, const QString& reason, Then then)
{
    if (!m_ctx.approvals) {
        then(call, false, tr("approvals are not available"));
        return;
    }
    action.agentId = thunderheadId();
    if (m_ctx.monitor)
        m_ctx.monitor->setState(thunderheadId(), AgentState::WaitingApproval, action.describe());
    const QString id = m_ctx.approvals->submit(action, reason);
    QPointer<McpCall> guard(call);
    QPointer<ApprovalQueue> approvals = m_ctx.approvals;
    QPointer<ActivityMonitor> monitor = m_ctx.monitor;
    auto decide = [guard, approvals, monitor, id, then](bool approved) {
        if (monitor)
            monitor->setState(thunderheadId(), AgentState::Thinking);
        if (!guard || guard->isFinished())
            return;
        const ApprovalRequest* r = approvals ? approvals->request(id) : nullptr;
        then(guard, approved, r ? r->note : QString());
    };
    connect(m_ctx.approvals, &ApprovalQueue::decided, call,
        [id, decide](const QString& decidedId, bool approved) {
            if (decidedId == id)
                decide(approved);
        });
    connect(call, &McpCall::cancelled, this, [approvals, id] {
        if (approvals)
            approvals->cancel(id, tr("The Thunderhead stopped waiting."));
    });
    if (const ApprovalRequest* r = m_ctx.approvals->request(id);
        r && r->status != ApprovalRequest::Status::Pending)
        decide(r->status == ApprovalRequest::Status::Approved);
}

// ------------------------------------------------------------------ Reading

QJsonObject ManagementTools::workspaceSummary() const
{
    const Workspace& ws = *m_ctx.workspace;
    QJsonArray rooms;
    for (const Room& room : ws.rooms()) {
        QJsonArray hallways;
        for (const Hallway& h : ws.hallwaysOf(room.id)) {
            hallways.append(
                QJsonObject { { QStringLiteral("to"), h.roomA == room.id ? h.roomB : h.roomA },
                    { QStringLiteral("open"), h.open } });
        }
        QJsonArray tasks;
        for (const Task& t : ws.tasksInRoom(room.id)) {
            QJsonObject task { { QStringLiteral("id"), t.id }, { QStringLiteral("title"), t.title },
                { QStringLiteral("status"), nameOf(t.status) } };
            if (!t.assigneeId.isEmpty())
                task.insert(QStringLiteral("assignee"), t.assigneeId);
            if (!t.resultSummary.isEmpty())
                task.insert(QStringLiteral("result"), t.resultSummary.left(300));
            tasks.append(task);
        }
        QJsonArray agents;
        for (const Agent& a : ws.agentsInRoom(room.id))
            agents.append(a.id);
        QJsonObject r { { QStringLiteral("id"), room.id }, { QStringLiteral("name"), room.name },
            { QStringLiteral("hallways"), hallways }, { QStringLiteral("agents"), agents } };
        if (room.kind == RoomKind::Thunderhead) {
            r.insert(QStringLiteral("kind"), QStringLiteral("thunderhead"));
        } else {
            r.insert(QStringLiteral("goal"), room.description);
            r.insert(QStringLiteral("folder"),
                room.location.path.isEmpty() ? QStringLiteral("(not set)")
                                             : QDir::toNativeSeparators(room.location.path));
            r.insert(QStringLiteral("tasks"), tasks);
        }
        rooms.append(r);
    }

    QJsonArray agents;
    for (const Agent& a : ws.agents()) {
        QJsonObject agent { { QStringLiteral("id"), a.id }, { QStringLiteral("name"), a.name },
            { QStringLiteral("role"), a.roleId },
            { QStringLiteral("provider"), a.provider.providerId },
            { QStringLiteral("room"), a.roomId },
            { QStringLiteral("permissions"), profileJson(a.permissions) } };
        if (!a.provider.model.isEmpty())
            agent.insert(QStringLiteral("model"), a.provider.model);
        if (m_ctx.monitor)
            agent.insert(QStringLiteral("state"), nameOf(m_ctx.monitor->activity(a.id).state));
        if (m_ctx.runtime && m_ctx.runtime->isRunning(a.id))
            agent.insert(QStringLiteral("working_on"), m_ctx.runtime->runningTask(a.id));
        agents.append(agent);
    }

    QJsonArray roles;
    for (const Role& role : ws.roles()) {
        roles.append(
            QJsonObject { { QStringLiteral("id"), role.id }, { QStringLiteral("name"), role.name },
                { QStringLiteral("tools"), QJsonArray::fromStringList(role.defaultTools) } });
    }

    QJsonArray providers;
    if (m_ctx.providers) {
        for (const ProviderConfig& p : m_ctx.providers->providers()) {
            providers.append(QJsonObject { { QStringLiteral("id"), p.id },
                { QStringLiteral("name"), p.displayName },
                { QStringLiteral("billing"), nameOf(p.billing) },
                { QStringLiteral("enabled"), p.enabled },
                { QStringLiteral("default_model"), p.defaultModel },
                { QStringLiteral("parallel"), p.maxConcurrent } });
        }
    }

    QJsonArray messages;
    if (m_ctx.bus) {
        const QList<HallwayEvent>& log = m_ctx.bus->log();
        for (qsizetype i = qMax<qsizetype>(0, log.size() - 10); i < log.size(); ++i)
            messages.append(log.at(i).describe(ws));
    }

    return {
        { QStringLiteral("workspace"), ws.name() },
        { QStringLiteral("paused"), m_ctx.safety && m_ctx.safety->isPaused() },
        { QStringLiteral("rooms"), rooms },
        { QStringLiteral("agents"), agents },
        { QStringLiteral("roles"), roles },
        { QStringLiteral("providers"), providers },
        { QStringLiteral("recent_hallway_events"), messages },
    };
}

void ManagementTools::listWorkspace(McpCall* call)
{
    call->finish(compact(workspaceSummary()));
}

void ManagementTools::readMemory(McpCall* call)
{
    const Room* room = findRoom(arg(call, "room"));
    if (!room || room->kind != RoomKind::Project)
        return call->fail(tr("There is no project room \"%1\".").arg(arg(call, "room")));
    QString error;
    QString memory = WorkspaceStore::readMemory(m_ctx.workspaceDir, room->id, &error);
    if (memory.isEmpty())
        memory = ProjectMemory::initialText(*room);
    call->finish(memory);
}

void ManagementTools::updateMemory(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const Room* room = findRoom(arg(call, "room"));
    if (!room || room->kind != RoomKind::Project)
        return call->fail(tr("There is no project room \"%1\".").arg(arg(call, "room")));
    const QString content = call->arguments().value(QStringLiteral("content")).toString();
    if (content.trimmed().isEmpty())
        return call->fail(tr("The memory cannot be empty."));
    if (ProjectMemory::exceedsCap(content))
        return call->fail(tr("That is %1 bytes; the limit is %2. Condense it.")
                              .arg(ProjectMemory::sizeBytes(content))
                              .arg(ProjectMemory::kDefaultCapBytes));
    QString error;
    if (!WorkspaceStore::writeMemory(m_ctx.workspaceDir, room->id, content, &error))
        return call->fail(error);
    call->finish(tr("Saved the memory for %1 (%2 bytes).")
                     .arg(room->name)
                     .arg(ProjectMemory::sizeBytes(content)));
}

// ------------------------------------------------------------------ Tasks

void ManagementTools::createTask(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const Room* room = findRoom(arg(call, "room"));
    if (!room || room->kind != RoomKind::Project)
        return call->fail(tr("There is no project room \"%1\".").arg(arg(call, "room")));
    Task task;
    task.roomId = room->id;
    task.title = arg(call, "title");
    task.description = call->arguments().value(QStringLiteral("description")).toString().trimmed();
    task.status = TaskStatus::Todo;
    if (const QString assignee = arg(call, "assignee"); !assignee.isEmpty()) {
        const Agent* agent = findAgent(assignee);
        if (!agent)
            return call->fail(tr("There is no agent \"%1\".").arg(assignee));
        task.assigneeId = agent->id;
    }
    QString error;
    if (!m_ctx.workspace->addTask(task, &error))
        return call->fail(error);
    call->finish(compact({ { QStringLiteral("id"), task.id },
        { QStringLiteral("message"),
            tr("Added \"%1\" to %2's board.").arg(task.title, room->name) } }));
}

void ManagementTools::updateTask(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const Task* found = findTask(arg(call, "task"));
    if (!found)
        return call->fail(tr("There is no task \"%1\".").arg(arg(call, "task")));
    Task task = *found;
    const QJsonObject& a = call->arguments();
    const bool running = m_ctx.runtime && !task.assigneeId.isEmpty()
        && m_ctx.runtime->runningTask(task.assigneeId) == task.id;
    if (a.contains(QStringLiteral("title")))
        task.title = arg(call, "title");
    if (a.contains(QStringLiteral("description")))
        task.description = a.value(QStringLiteral("description")).toString().trimmed();
    if (a.contains(QStringLiteral("result")))
        task.resultSummary = a.value(QStringLiteral("result")).toString().trimmed();
    if (a.contains(QStringLiteral("status"))) {
        TaskStatus status;
        if (!fromName(arg(call, "status"), &status))
            return call->fail(tr("Unknown status \"%1\".").arg(arg(call, "status")));
        if (running && status != task.status)
            return call->fail(tr("An agent is working on this task; stop it first."));
        task.status = status;
    }
    if (a.contains(QStringLiteral("assignee"))) {
        const QString key = arg(call, "assignee");
        const Agent* agent = key.isEmpty() ? nullptr : findAgent(key);
        if (!key.isEmpty() && !agent)
            return call->fail(tr("There is no agent \"%1\".").arg(key));
        const QString id = agent ? agent->id : QString();
        if (running && id != task.assigneeId)
            return call->fail(tr("An agent is working on this task; stop it first."));
        task.assigneeId = id;
    }
    QString error;
    if (!m_ctx.workspace->updateTask(task, &error))
        return call->fail(error);
    call->finish(tr("Updated \"%1\".").arg(task.title));
}

void ManagementTools::assignTask(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const Task* found = findTask(arg(call, "task"));
    if (!found)
        return call->fail(tr("There is no task \"%1\".").arg(arg(call, "task")));
    const Agent* agent = findAgent(arg(call, "agent"));
    if (!agent)
        return call->fail(tr("There is no agent \"%1\".").arg(arg(call, "agent")));
    const QString taskId = found->id;
    const QString agentId = agent->id;
    if (m_ctx.runtime && m_ctx.runtime->isRunning(agentId))
        return call->fail(tr("%1 is already working on a task.").arg(agent->name));

    QString error;
    if (!moveAgentTo(*agent, found->roomId, &error))
        return call->fail(error);
    Task task = *m_ctx.workspace->task(taskId);
    task.assigneeId = agentId;
    if (task.status == TaskStatus::Backlog || task.status == TaskStatus::Blocked
        || task.status == TaskStatus::Done)
        task.status = TaskStatus::Todo;
    if (!m_ctx.workspace->updateTask(task, &error))
        return call->fail(error);

    const QString name = m_ctx.workspace->agent(agentId)->name;
    const bool start = call->arguments().value(QStringLiteral("start")).toBool(true);
    if (!start)
        return call->finish(tr("Assigned \"%1\" to %2.").arg(task.title, name));
    if (!m_ctx.runtime)
        return call->fail(tr("Agents cannot run right now."));
    if (!m_ctx.runtime->startTask(taskId, &error))
        return call->fail(
            tr("Assigned \"%1\" to %2, but it could not start: %3").arg(task.title, name, error));
    call->finish(
        tr("%1 started on \"%2\". You will be told when it finishes.").arg(name, task.title));
}

void ManagementTools::stopAgent(McpCall* call)
{
    const Agent* agent = findAgent(arg(call, "agent"));
    if (!agent)
        return call->fail(tr("There is no agent \"%1\".").arg(arg(call, "agent")));
    if (!m_ctx.runtime || !m_ctx.runtime->isRunning(agent->id))
        return call->finish(tr("%1 was not working on anything.").arg(agent->name));
    const QString reason = arg(call, "reason");
    m_ctx.runtime->stopAgent(agent->id,
        reason.isEmpty() ? tr("Stopped by the Thunderhead.")
                         : tr("Stopped by the Thunderhead: %1").arg(reason));
    call->finish(tr("Stopped %1.").arg(agent->name));
}

void ManagementTools::moveAgent(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const Agent* agent = findAgent(arg(call, "agent"));
    if (!agent)
        return call->fail(tr("There is no agent \"%1\".").arg(arg(call, "agent")));
    const Room* room = findRoom(arg(call, "room"));
    if (!room)
        return call->fail(tr("There is no room \"%1\".").arg(arg(call, "room")));
    const QString name = agent->name;
    const QString roomName = room->name;
    QString error;
    if (!moveAgentTo(*agent, room->id, &error))
        return call->fail(error);
    call->finish(tr("%1 is on the way to %2.").arg(name, roomName));
}

// ------------------------------------------------------------------ Agents

void ManagementTools::createAgent(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const Room* room = findRoom(arg(call, "room"));
    if (!room)
        return call->fail(tr("There is no room \"%1\".").arg(arg(call, "room")));
    const QString roleId = arg(call, "role").toLower();
    if (!m_ctx.workspace->role(roleId))
        return call->fail(tr("There is no role \"%1\".").arg(roleId));
    const QString providerId = arg(call, "provider");
    const ProviderConfig* provider
        = m_ctx.providers ? m_ctx.providers->provider(providerId) : nullptr;
    if (!provider)
        return call->fail(tr("There is no provider \"%1\".").arg(providerId));
    if (!provider->enabled)
        return call->fail(tr("The provider %1 is turned off.").arg(provider->displayName));
    if (provider->billing == BillingKind::ApiKey)
        return call->fail(tr("Agents on pay-per-use API keys arrive after v1; use a local "
                             "provider or Claude Code."));

    Agent agent;
    agent.name = arg(call, "name");
    agent.roleId = roleId;
    agent.roomId = room->id;
    agent.provider = { provider->id, arg(call, "model") };
    // Reading the repository's state is harmless; everything else is asked for.
    agent.permissions.gitActions
        = { QStringLiteral("status"), QStringLiteral("diff"), QStringLiteral("log") };
    QString error;
    if (!m_ctx.workspace->addAgent(agent, &error))
        return call->fail(error);

    PermissionProfile wanted = agent.permissions;
    for (const QString& c : stringList(call->arguments().value(QStringLiteral("commands"))))
        wanted.allowedCommands << c;
    for (const QString& g : stringList(call->arguments().value(QStringLiteral("git_actions")))) {
        if (!wanted.gitActions.contains(g))
            wanted.gitActions << g;
    }
    const QString created = compact({ { QStringLiteral("id"), agent.id },
        { QStringLiteral("message"),
            tr("%1 joined %2 as a %3 on %4.")
                .arg(agent.name, room->name, roleId, provider->displayName) } });
    if (wanted == agent.permissions)
        return call->finish(created);

    // The agent exists; its extra permissions are the user's decision.
    const PermissionEnforcer enforcer(*m_ctx.workspace, m_ctx.safety, m_ctx.ledger);
    const Decision decision = enforcer.checkProfileChange(agent.id, wanted);
    const QString agentId = agent.id;
    auto apply = [this, agentId, wanted, created](McpCall* c, bool approved, const QString& note) {
        const Agent* a = m_ctx.workspace->agent(agentId);
        if (!a)
            return c->fail(tr("The agent was removed."));
        if (!approved)
            return c->finish(created + QLatin1Char('\n')
                + tr("The user did not approve its permissions%1; it has none beyond reading git "
                     "status.")
                      .arg(note.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(note)));
        Agent updated = *a;
        updated.permissions = wanted;
        QString err;
        if (!m_ctx.workspace->updateAgent(updated, &err))
            return c->fail(err);
        c->finish(created + QLatin1Char('\n') + tr("Its permissions are set."));
    };
    if (decision.verdict == Verdict::Allow)
        return apply(call, true, {});
    if (decision.verdict == Verdict::Deny)
        return call->finish(created + QLatin1Char('\n') + decision.reason);
    ActionRequest action;
    action.kind = ActionKind::ChangePermissions;
    action.summary = tr("New agent %1 in %2: %3").arg(agent.name, room->name, decision.reason);
    askUser(call, action, decision.reason, apply);
}

void ManagementTools::setPermissions(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const Agent* agent = findAgent(arg(call, "agent"));
    if (!agent)
        return call->fail(tr("There is no agent \"%1\".").arg(arg(call, "agent")));
    const QJsonObject& a = call->arguments();
    PermissionProfile wanted = agent->permissions;
    if (a.contains(QStringLiteral("commands")))
        wanted.allowedCommands = stringList(a.value(QStringLiteral("commands")));
    if (a.contains(QStringLiteral("git_actions"))) {
        wanted.gitActions = stringList(a.value(QStringLiteral("git_actions")));
        for (const QString& g : std::as_const(wanted.gitActions)) {
            if (!PermissionProfile::knownGitActions().contains(g))
                return call->fail(tr("Unknown git action \"%1\".").arg(g));
        }
    }
    if (a.contains(QStringLiteral("folders"))) {
        wanted.allowedPaths = stringList(a.value(QStringLiteral("folders")));
        for (const QString& p : std::as_const(wanted.allowedPaths)) {
            if (QDir::isRelativePath(p))
                return call->fail(tr("Folders must be absolute paths (\"%1\").").arg(p));
        }
    }
    if (a.contains(QStringLiteral("hosts")))
        wanted.allowedHosts = stringList(a.value(QStringLiteral("hosts")));
    if (a.contains(QStringLiteral("daily_spend_limit_usd")))
        wanted.spendLimitUsd
            = qMax(0.0, a.value(QStringLiteral("daily_spend_limit_usd")).toDouble());
    if (wanted == agent->permissions)
        return call->finish(tr("Nothing changed."));

    const PermissionEnforcer enforcer(*m_ctx.workspace, m_ctx.safety, m_ctx.ledger);
    const Decision decision = enforcer.checkProfileChange(agent->id, wanted);
    const QString agentId = agent->id;
    auto apply = [this, agentId, wanted](McpCall* c, bool approved, const QString& note) {
        const Agent* current = m_ctx.workspace->agent(agentId);
        if (!current)
            return c->fail(tr("The agent was removed."));
        if (!approved)
            return c->fail(
                tr("The user did not approve this%1.")
                    .arg(note.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(note)));
        Agent updated = *current;
        updated.permissions = wanted;
        QString err;
        if (!m_ctx.workspace->updateAgent(updated, &err))
            return c->fail(err);
        c->finish(tr("%1's permissions are now: %2")
                      .arg(updated.name, compact(profileJson(updated.permissions))));
    };
    switch (decision.verdict) {
    case Verdict::Allow:
        return apply(call, true, {});
    case Verdict::Deny:
        return call->fail(decision.reason);
    case Verdict::NeedsApproval:
        break;
    }
    ActionRequest action;
    action.kind = ActionKind::ChangePermissions;
    action.summary = decision.reason;
    askUser(call, action, decision.reason, apply);
}

// ------------------------------------------------------------------ Projects

void ManagementTools::createTeam(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const QString name = arg(call, "name");
    const QString goal = arg(call, "goal");
    const QString folder = QDir::cleanPath(arg(call, "folder"));
    if (name.isEmpty())
        return call->fail(tr("A team needs a name."));
    const bool hasFolder = !arg(call, "folder").isEmpty();
    if (hasFolder && QDir::isRelativePath(folder))
        return call->fail(tr("The folder must be an absolute path."));
    const QString connectKey = arg(call, "connect_to");
    const Room* connectTo
        = connectKey.isEmpty() ? &m_ctx.workspace->thunderheadRoom() : findRoom(connectKey);
    if (!connectTo)
        return call->fail(tr("There is no room \"%1\".").arg(connectKey));
    const QString connectId = connectTo->id;

    ActionRequest action;
    action.kind = ActionKind::CreateTeam;
    action.path = hasFolder ? folder : QString();
    action.summary = hasFolder ? tr("Create the team \"%1\" (goal: %2) working in %3")
                                     .arg(name, goal, QDir::toNativeSeparators(folder))
                               : tr("Create the team \"%1\" (goal: %2)").arg(name, goal);
    const QString reason = tr("Creating a new team always needs your approval.");
    askUser(call, action, reason,
        [this, name, goal, folder, hasFolder, connectId](
            McpCall* c, bool approved, const QString& note) {
            if (!approved)
                return c->fail(
                    tr("The user did not approve the new team%1.")
                        .arg(note.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(note)));
            if (hasFolder && !QDir().mkpath(folder))
                return c->fail(
                    tr("Could not create the folder %1.").arg(QDir::toNativeSeparators(folder)));
            Room room;
            room.name = name;
            room.description = goal;
            room.location = { LocationKind::Local, hasFolder ? folder : QString() };
            room.position = freeRoomPosition(*m_ctx.workspace, connectId);
            QString error;
            if (!m_ctx.workspace->addRoom(room, &error))
                return c->fail(error);
            if (m_ctx.workspace->room(connectId))
                m_ctx.workspace->connectRooms(room.id, connectId, &error);
            if (!m_ctx.workspaceDir.isEmpty())
                WorkspaceStore::writeMemory(
                    m_ctx.workspaceDir, room.id, ProjectMemory::initialText(room));
            c->finish(compact({ { QStringLiteral("id"), room.id },
                { QStringLiteral("message"), tr("Created the team \"%1\".").arg(name) } }));
        });
}

void ManagementTools::updateProject(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const Room* found = findRoom(arg(call, "room"));
    if (!found || found->kind != RoomKind::Project)
        return call->fail(tr("There is no project room \"%1\".").arg(arg(call, "room")));
    Room room = *found;
    if (call->arguments().contains(QStringLiteral("name")) && !arg(call, "name").isEmpty())
        room.name = arg(call, "name");
    if (call->arguments().contains(QStringLiteral("goal")))
        room.description = arg(call, "goal");
    QString error;
    if (!m_ctx.workspace->updateRoom(room, &error))
        return call->fail(error);
    call->finish(tr("Updated %1.").arg(room.name));
}

void ManagementTools::setProjectFolder(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    const Room* room = findRoom(arg(call, "room"));
    if (!room || room->kind != RoomKind::Project)
        return call->fail(tr("There is no project room \"%1\".").arg(arg(call, "room")));
    const QString folder = QDir::cleanPath(arg(call, "folder"));
    if (arg(call, "folder").isEmpty() || QDir::isRelativePath(folder))
        return call->fail(tr("The folder must be an absolute path."));
    const QString roomId = room->id;
    ActionRequest action;
    action.kind = ActionKind::ChangePermissions;
    action.path = folder;
    action.summary = tr("Use %1 as the project folder for %2 (its agents may read and write there)")
                         .arg(QDir::toNativeSeparators(folder), room->name);
    askUser(call, action, tr("A project folder gives the team's agents access to it."),
        [this, roomId, folder](McpCall* c, bool approved, const QString& note) {
            if (!approved)
                return c->fail(
                    tr("The user did not approve the folder%1.")
                        .arg(note.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(note)));
            const Room* current = m_ctx.workspace->room(roomId);
            if (!current)
                return c->fail(tr("The room was removed."));
            if (!QDir().mkpath(folder))
                return c->fail(
                    tr("Could not create the folder %1.").arg(QDir::toNativeSeparators(folder)));
            Room updated = *current;
            updated.location = { LocationKind::Local, folder };
            QString error;
            if (!m_ctx.workspace->updateRoom(updated, &error))
                return c->fail(error);
            c->finish(
                tr("%1 now works in %2.").arg(updated.name, QDir::toNativeSeparators(folder)));
        });
}

// ------------------------------------------------------------------ Messages

void ManagementTools::sendMessage(McpCall* call)
{
    if (!m_ctx.bus)
        return call->fail(tr("Messaging is not available."));
    const Room* room = findRoom(arg(call, "to_room"));
    if (!room)
        return call->fail(tr("There is no room \"%1\".").arg(arg(call, "to_room")));
    QString error;
    const QString id = m_ctx.bus->send(call->client().agentId, room->id,
        call->arguments().value(QStringLiteral("text")).toString(), &error);
    if (id.isEmpty())
        return call->fail(error);
    call->finish(tr("Sent to %1 (message %2).").arg(room->name, id.left(8)));
}

void ManagementTools::askThunderhead(McpCall* call)
{
    if (!m_ctx.bus)
        return call->fail(tr("Messaging is not available."));
    QString error;
    const QString id = m_ctx.bus->send(call->client().agentId, thunderheadId(),
        call->arguments().value(QStringLiteral("question")).toString(), &error);
    if (id.isEmpty())
        return call->fail(error);
    call->finish(tr("The Thunderhead has your message. Carry on with what you can, or finish "
                    "with TASK BLOCKED if you cannot continue without an answer."));
}

void ManagementTools::vetoMessage(McpCall* call)
{
    if (!m_ctx.bus)
        return call->fail(tr("Messaging is not available."));
    QString error;
    if (!m_ctx.bus->veto(arg(call, "message"), arg(call, "reason"), &error))
        return call->fail(error);
    call->finish(tr("Vetoed; nobody will receive it."));
}

void ManagementTools::requestApproval(McpCall* call)
{
    if (refuseIfPaused(call))
        return;
    ActionRequest action;
    action.kind = ActionKind::Other;
    action.summary = arg(call, "action");
    if (action.summary.isEmpty())
        return call->fail(tr("Say what the action is."));
    askUser(call, action, arg(call, "reason"), [](McpCall* c, bool approved, const QString& note) {
        const QString suffix = note.isEmpty() ? QString() : QStringLiteral(" Note: %1").arg(note);
        c->finish(approved ? tr("Approved.%1").arg(suffix) : tr("Denied.%1").arg(suffix));
    });
}

void ManagementTools::reportToUser(McpCall* call)
{
    const QString message = call->arguments().value(QStringLiteral("text")).toString().trimmed();
    if (message.isEmpty())
        return call->fail(tr("The report is empty."));
    if (m_ctx.reportToUser)
        m_ctx.reportToUser(message);
    call->finish(tr("Posted."));
}

} // namespace thunderhead::core
