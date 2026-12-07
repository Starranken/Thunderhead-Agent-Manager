#include "core/model/Workspace.h"

#include <QSet>

#include <cmath>

namespace thunderhead::core {

namespace {

template <typename T> qsizetype indexOf(const QList<T>& list, const QString& id)
{
    for (qsizetype i = 0; i < list.size(); ++i) {
        if (list.at(i).id == id)
            return i;
    }
    return -1;
}

template <typename T> const T* find(const QList<T>& list, const QString& id)
{
    const qsizetype i = indexOf(list, id);
    return i < 0 ? nullptr : &list.at(i);
}

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

bool succeed(QString* error)
{
    if (error)
        error->clear();
    return true;
}

// QDateTime has millisecond precision, and files store ISO 8601 with
// milliseconds, so timestamps survive a save/load round trip unchanged.
QDateTime nowUtc()
{
    return QDateTime::currentDateTimeUtc();
}

Role makeRole(const char* id, const QString& name, const QString& prompt, QStringList tools)
{
    Role role;
    role.id = QString::fromLatin1(id);
    role.name = name;
    role.systemPrompt = prompt;
    role.defaultTools = std::move(tools);
    return role;
}

} // namespace

Workspace::Workspace(const QString& name, QObject* parent)
    : QObject(parent)
    , m_name(name)
{
    Room hub;
    hub.id = thunderheadRoomId();
    hub.name = tr("Thunderhead");
    hub.kind = RoomKind::Thunderhead;
    hub.description = tr("The central room, where the Thunderhead directs every team.");
    m_rooms.append(hub);
}

std::unique_ptr<Workspace> Workspace::createDefault(const QString& name)
{
    auto workspace = std::make_unique<Workspace>(name);
    const QStringList fileTools
        = { QStringLiteral("read_file"), QStringLiteral("write_file"), QStringLiteral("list_dir") };

    Role roles[] = {
        makeRole("coder", tr("Coder"),
            tr("You write and change code to complete the task you are given. Keep changes "
               "focused, explain what you changed, and report anything you could not finish."),
            fileTools + QStringList { QStringLiteral("run_command"), QStringLiteral("git") }),
        makeRole("tester", tr("Tester"),
            tr("You write and run tests for the work in your project, and report clearly what "
               "passes, what fails, and why."),
            fileTools + QStringList { QStringLiteral("run_command") }),
        makeRole("reviewer", tr("Reviewer"),
            tr("You review other agents' work for correctness, clarity and risk, and say what "
               "must change before it is done."),
            fileTools),
        makeRole("researcher", tr("Researcher"),
            tr("You gather and summarise the information a task needs, and say how confident "
               "you are in each finding."),
            fileTools),
    };
    for (Role& role : roles)
        workspace->addRole(role);
    return workspace;
}

void Workspace::setName(const QString& name)
{
    if (name == m_name)
        return;
    m_name = name;
    emit nameChanged(m_name);
    emit changed();
}

// ------------------------------------------------------------------ Reading

const Room* Workspace::room(const QString& id) const
{
    return find(m_rooms, id);
}
const Hallway* Workspace::hallway(const QString& id) const
{
    return find(m_hallways, id);
}
const Role* Workspace::role(const QString& id) const
{
    return find(m_roles, id);
}
const Agent* Workspace::agent(const QString& id) const
{
    return find(m_agents, id);
}
const Task* Workspace::task(const QString& id) const
{
    return find(m_tasks, id);
}

const Room& Workspace::thunderheadRoom() const
{
    const Room* hub = room(thunderheadRoomId());
    Q_ASSERT(hub); // guaranteed by construction and by removeRoom()
    return *hub;
}

QList<Task> Workspace::tasksInRoom(const QString& roomId) const
{
    QList<Task> result;
    for (const Task& t : m_tasks) {
        if (t.roomId == roomId)
            result.append(t);
    }
    return result;
}

QList<Agent> Workspace::agentsInRoom(const QString& roomId) const
{
    QList<Agent> result;
    for (const Agent& a : m_agents) {
        if (a.roomId == roomId)
            result.append(a);
    }
    return result;
}

QList<Hallway> Workspace::hallwaysOf(const QString& roomId) const
{
    QList<Hallway> result;
    for (const Hallway& h : m_hallways) {
        if (h.touches(roomId))
            result.append(h);
    }
    return result;
}

// ------------------------------------------------------------------ Rules

QString Workspace::checkRoom(const Room& r, bool isNew) const
{
    if (!isValidId(r.id))
        return tr("\"%1\" is not a valid room id.").arg(r.id);
    const Room* existing = room(r.id);
    if (isNew && existing)
        return tr("A room with id \"%1\" already exists.").arg(r.id);
    if (!isNew && !existing)
        return tr("There is no room with id \"%1\".").arg(r.id);
    if (r.name.trimmed().isEmpty())
        return tr("A room needs a name.");

    const bool isHubId = r.id == thunderheadRoomId();
    if (isHubId != (r.kind == RoomKind::Thunderhead))
        return tr("Only the central room can be the Thunderhead's room.");
    return {};
}

QString Workspace::checkHallway(const Hallway& h, bool isNew) const
{
    if (!isValidId(h.id))
        return tr("\"%1\" is not a valid hallway id.").arg(h.id);
    const Hallway* existing = hallway(h.id);
    if (isNew && existing)
        return tr("A hallway with id \"%1\" already exists.").arg(h.id);
    if (!isNew && !existing)
        return tr("There is no hallway with id \"%1\".").arg(h.id);
    if (!room(h.roomA) || !room(h.roomB))
        return tr("A hallway must connect two existing rooms.");
    if (h.roomA == h.roomB)
        return tr("A hallway cannot connect a room to itself.");
    for (const Hallway& other : m_hallways) {
        if (other.id != h.id && other.connects(h.roomA, h.roomB))
            return tr("Those rooms are already connected.");
    }
    return {};
}

QString Workspace::checkRole(const Role& r, bool isNew) const
{
    if (!isValidId(r.id))
        return tr("\"%1\" is not a valid role id.").arg(r.id);
    const Role* existing = role(r.id);
    if (isNew && existing)
        return tr("A role with id \"%1\" already exists.").arg(r.id);
    if (!isNew && !existing)
        return tr("There is no role with id \"%1\".").arg(r.id);
    if (r.name.trimmed().isEmpty())
        return tr("A role needs a name.");
    return {};
}

QString Workspace::checkAgent(const Agent& a, bool isNew) const
{
    if (!isValidId(a.id))
        return tr("\"%1\" is not a valid agent id.").arg(a.id);
    const Agent* existing = agent(a.id);
    if (isNew && existing)
        return tr("An agent with id \"%1\" already exists.").arg(a.id);
    if (!isNew && !existing)
        return tr("There is no agent with id \"%1\".").arg(a.id);
    if (a.name.trimmed().isEmpty())
        return tr("An agent needs a name.");
    if (!role(a.roleId))
        return tr("Agent \"%1\" has an unknown role \"%2\".").arg(a.name, a.roleId);
    if (!room(a.roomId))
        return tr("Agent \"%1\" is in an unknown room \"%2\".").arg(a.name, a.roomId);

    const PermissionProfile& p = a.permissions;
    for (const QString& action : p.gitActions) {
        if (!PermissionProfile::knownGitActions().contains(action))
            return tr("Agent \"%1\" has an unknown git action \"%2\".").arg(a.name, action);
    }
    if (!std::isfinite(p.spendLimitUsd) || p.spendLimitUsd < 0.0)
        return tr("Agent \"%1\" has an invalid spending limit.").arg(a.name);
    return {};
}

QString Workspace::checkTask(const Task& t, bool isNew) const
{
    if (!isValidId(t.id))
        return tr("\"%1\" is not a valid task id.").arg(t.id);
    const Task* existing = task(t.id);
    if (isNew && existing)
        return tr("A task with id \"%1\" already exists.").arg(t.id);
    if (!isNew && !existing)
        return tr("There is no task with id \"%1\".").arg(t.id);
    if (t.title.trimmed().isEmpty())
        return tr("A task needs a title.");
    const Room* r = room(t.roomId);
    if (!r)
        return tr("Task \"%1\" is in an unknown room \"%2\".").arg(t.title, t.roomId);
    if (r->kind != RoomKind::Project)
        return tr("Tasks belong to project rooms, not the Thunderhead's room.");
    if (!t.assigneeId.isEmpty() && !agent(t.assigneeId))
        return tr("Task \"%1\" is assigned to an unknown agent \"%2\".").arg(t.title, t.assigneeId);
    for (const QString& dep : t.dependsOn) {
        if (dep == t.id)
            return tr("Task \"%1\" cannot wait for itself.").arg(t.title);
        if (!task(dep))
            return tr("Task \"%1\" waits for an unknown task \"%2\".").arg(t.title, dep);
    }
    // No cycles: following what waits for what must never lead back here.
    QStringList stack = t.dependsOn;
    QSet<QString> seen;
    while (!stack.isEmpty()) {
        const QString id = stack.takeLast();
        if (id == t.id)
            return tr("Task \"%1\" would wait for itself through other tasks.").arg(t.title);
        if (seen.contains(id))
            continue;
        seen.insert(id);
        if (const Task* other = task(id))
            stack += other->dependsOn;
    }
    return {};
}

void Workspace::notify(
    void (Workspace::*signal)(EntityKind, const QString&), EntityKind kind, const QString& id)
{
    emit(this->*signal)(kind, id);
    emit changed();
}

// ------------------------------------------------------------------ Rooms

bool Workspace::addRoom(Room& r, QString* error)
{
    if (r.id.isEmpty())
        r.id = newId();
    if (const QString problem = checkRoom(r, true); !problem.isEmpty())
        return fail(error, problem);
    m_rooms.append(r);
    notify(&Workspace::entityAdded, EntityKind::Room, r.id);
    return succeed(error);
}

bool Workspace::updateRoom(const Room& r, QString* error)
{
    if (const QString problem = checkRoom(r, false); !problem.isEmpty())
        return fail(error, problem);
    m_rooms[indexOf(m_rooms, r.id)] = r;
    notify(&Workspace::entityChanged, EntityKind::Room, r.id);
    return succeed(error);
}

bool Workspace::removeRoom(const QString& id, QString* error)
{
    if (id == thunderheadRoomId())
        return fail(error, tr("The Thunderhead's room cannot be removed."));
    const qsizetype index = indexOf(m_rooms, id);
    if (index < 0)
        return fail(error, tr("There is no room with id \"%1\".").arg(id));

    // Cascade first, so every signal describes a consistent workspace.
    for (const Task& t : tasksInRoom(id))
        removeTask(t.id);
    for (const Hallway& h : hallwaysOf(id))
        removeHallway(h.id);
    for (Agent a : agentsInRoom(id)) {
        a.roomId = thunderheadRoomId();
        updateAgent(a);
    }

    m_rooms.removeAt(index);
    notify(&Workspace::entityRemoved, EntityKind::Room, id);
    return succeed(error);
}

// ------------------------------------------------------------------ Hallways

bool Workspace::addHallway(Hallway& h, QString* error)
{
    if (h.id.isEmpty())
        h.id = newId();
    if (const QString problem = checkHallway(h, true); !problem.isEmpty())
        return fail(error, problem);
    m_hallways.append(h);
    notify(&Workspace::entityAdded, EntityKind::Hallway, h.id);
    return succeed(error);
}

bool Workspace::updateHallway(const Hallway& h, QString* error)
{
    if (const QString problem = checkHallway(h, false); !problem.isEmpty())
        return fail(error, problem);
    m_hallways[indexOf(m_hallways, h.id)] = h;
    notify(&Workspace::entityChanged, EntityKind::Hallway, h.id);
    return succeed(error);
}

bool Workspace::removeHallway(const QString& id, QString* error)
{
    const qsizetype index = indexOf(m_hallways, id);
    if (index < 0)
        return fail(error, tr("There is no hallway with id \"%1\".").arg(id));
    m_hallways.removeAt(index);
    notify(&Workspace::entityRemoved, EntityKind::Hallway, id);
    return succeed(error);
}

QString Workspace::connectRooms(const QString& roomA, const QString& roomB, QString* error)
{
    Hallway h;
    h.roomA = roomA;
    h.roomB = roomB;
    return addHallway(h, error) ? h.id : QString();
}

// ------------------------------------------------------------------ Roles

bool Workspace::addRole(Role& r, QString* error)
{
    if (r.id.isEmpty())
        r.id = newId();
    if (const QString problem = checkRole(r, true); !problem.isEmpty())
        return fail(error, problem);
    m_roles.append(r);
    notify(&Workspace::entityAdded, EntityKind::Role, r.id);
    return succeed(error);
}

bool Workspace::updateRole(const Role& r, QString* error)
{
    if (const QString problem = checkRole(r, false); !problem.isEmpty())
        return fail(error, problem);
    m_roles[indexOf(m_roles, r.id)] = r;
    notify(&Workspace::entityChanged, EntityKind::Role, r.id);
    return succeed(error);
}

bool Workspace::removeRole(const QString& id, QString* error)
{
    const qsizetype index = indexOf(m_roles, id);
    if (index < 0)
        return fail(error, tr("There is no role with id \"%1\".").arg(id));
    for (const Agent& a : m_agents) {
        if (a.roleId == id)
            return fail(error, tr("Agent \"%1\" still has this role.").arg(a.name));
    }
    m_roles.removeAt(index);
    notify(&Workspace::entityRemoved, EntityKind::Role, id);
    return succeed(error);
}

// ------------------------------------------------------------------ Agents

bool Workspace::addAgent(Agent& a, QString* error)
{
    if (a.id.isEmpty())
        a.id = newId();
    if (a.roomId.isEmpty())
        a.roomId = thunderheadRoomId(); // new agents start in the central room
    if (const QString problem = checkAgent(a, true); !problem.isEmpty())
        return fail(error, problem);
    m_agents.append(a);
    notify(&Workspace::entityAdded, EntityKind::Agent, a.id);
    return succeed(error);
}

bool Workspace::updateAgent(const Agent& a, QString* error)
{
    if (const QString problem = checkAgent(a, false); !problem.isEmpty())
        return fail(error, problem);
    m_agents[indexOf(m_agents, a.id)] = a;
    notify(&Workspace::entityChanged, EntityKind::Agent, a.id);
    return succeed(error);
}

bool Workspace::removeAgent(const QString& id, QString* error)
{
    const qsizetype index = indexOf(m_agents, id);
    if (index < 0)
        return fail(error, tr("There is no agent with id \"%1\".").arg(id));

    m_agents.removeAt(index);
    for (Task t : m_tasks) {
        if (t.assigneeId == id) {
            t.assigneeId.clear();
            updateTask(t);
        }
    }
    notify(&Workspace::entityRemoved, EntityKind::Agent, id);
    return succeed(error);
}

// ------------------------------------------------------------------ Tasks

bool Workspace::addTask(Task& t, QString* error)
{
    if (t.id.isEmpty())
        t.id = newId();
    if (const QString problem = checkTask(t, true); !problem.isEmpty())
        return fail(error, problem);
    const QDateTime now = nowUtc();
    if (!t.createdAt.isValid())
        t.createdAt = now;
    if (!t.updatedAt.isValid())
        t.updatedAt = t.createdAt;
    m_tasks.append(t);
    notify(&Workspace::entityAdded, EntityKind::Task, t.id);
    return succeed(error);
}

bool Workspace::updateTask(const Task& t, QString* error)
{
    if (const QString problem = checkTask(t, false); !problem.isEmpty())
        return fail(error, problem);
    Task& stored = m_tasks[indexOf(m_tasks, t.id)];
    const QDateTime createdAt = stored.createdAt; // creation time never changes
    stored = t;
    stored.createdAt = createdAt;
    stored.updatedAt = nowUtc();
    notify(&Workspace::entityChanged, EntityKind::Task, t.id);
    return succeed(error);
}

bool Workspace::removeTask(const QString& id, QString* error)
{
    const qsizetype index = indexOf(m_tasks, id);
    if (index < 0)
        return fail(error, tr("There is no task with id \"%1\".").arg(id));
    m_tasks.removeAt(index);
    notify(&Workspace::entityRemoved, EntityKind::Task, id);
    // Nothing waits for a task that is gone.
    for (Task& t : m_tasks) {
        if (t.dependsOn.removeAll(id) > 0)
            notify(&Workspace::entityChanged, EntityKind::Task, t.id);
    }
    return succeed(error);
}

// ------------------------------------------------------------------ Validation

QStringList Workspace::validate() const
{
    QStringList problems;

    auto checkIds = [&problems](const auto& list, const QString& what) {
        QSet<QString> seen;
        for (const auto& item : list) {
            if (item.id.isEmpty())
                problems << tr("A %1 has no id.").arg(what);
            else if (seen.contains(item.id))
                problems << tr("Two %1s share the id \"%2\".").arg(what, item.id);
            seen.insert(item.id);
        }
    };
    checkIds(m_rooms, tr("room"));
    checkIds(m_hallways, tr("hallway"));
    checkIds(m_roles, tr("role"));
    checkIds(m_agents, tr("agent"));
    checkIds(m_tasks, tr("task"));
    if (!problems.isEmpty())
        return problems; // the checks below assume unique ids

    if (!room(thunderheadRoomId()))
        problems << tr("The Thunderhead's room is missing.");

    auto collect = [&problems](const QString& problem) {
        if (!problem.isEmpty())
            problems << problem;
    };
    for (const Room& r : m_rooms)
        collect(checkRoom(r, false));
    for (const Hallway& h : m_hallways)
        collect(checkHallway(h, false));
    for (const Role& r : m_roles)
        collect(checkRole(r, false));
    for (const Agent& a : m_agents)
        collect(checkAgent(a, false));
    for (const Task& t : m_tasks)
        collect(checkTask(t, false));
    return problems;
}

} // namespace thunderhead::core
