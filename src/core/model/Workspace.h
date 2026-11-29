#pragma once

#include "core/model/Entities.h"

#include <QList>
#include <QObject>

#include <memory>

namespace thunderhead::core {

// The whole world the user manages: rooms, hallways, roles, agents and tasks.
//
// All changes go through the mutators below, which enforce the rules that keep
// the model consistent (every reference points at something that exists, the
// Thunderhead room is always present, and so on). A mutator that refuses a
// change returns false, leaves the workspace untouched, and explains why in
// *error. Every successful change emits one entity signal plus changed().
class Workspace : public QObject {
    Q_OBJECT
public:
    // Fixed id of the central room, the same in every workspace.
    static constexpr const char* kThunderheadRoomId = "thunderhead";
    static QString thunderheadRoomId() { return QString::fromLatin1(kThunderheadRoomId); }

    enum class EntityKind { Room, Hallway, Role, Agent, Task };
    Q_ENUM(EntityKind)

    // An empty workspace: just the Thunderhead room.
    explicit Workspace(const QString& name, QObject* parent = nullptr);

    // An empty workspace plus the standard roles (coder, tester, reviewer, researcher).
    static std::unique_ptr<Workspace> createDefault(const QString& name);

    QString name() const { return m_name; }
    void setName(const QString& name);

    // ---- Reading
    const QList<Room>& rooms() const { return m_rooms; }
    const QList<Hallway>& hallways() const { return m_hallways; }
    const QList<Role>& roles() const { return m_roles; }
    const QList<Agent>& agents() const { return m_agents; }
    const QList<Task>& tasks() const { return m_tasks; }

    // Lookups return nullptr when the id is unknown. Pointers stay valid only
    // until the next change to the workspace.
    const Room* room(const QString& id) const;
    const Hallway* hallway(const QString& id) const;
    const Role* role(const QString& id) const;
    const Agent* agent(const QString& id) const;
    const Task* task(const QString& id) const;

    const Room& thunderheadRoom() const;
    QList<Task> tasksInRoom(const QString& roomId) const;
    QList<Agent> agentsInRoom(const QString& roomId) const;
    QList<Hallway> hallwaysOf(const QString& roomId) const;

    // ---- Changing. An entity with an empty id is given a new one; the id
    // actually used is written back through the reference.
    bool addRoom(Room& room, QString* error = nullptr);
    bool updateRoom(const Room& room, QString* error = nullptr);
    // Also removes the room's tasks and hallways, and moves its agents to the
    // Thunderhead room. The Thunderhead room itself cannot be removed.
    bool removeRoom(const QString& id, QString* error = nullptr);

    bool addHallway(Hallway& hallway, QString* error = nullptr);
    bool updateHallway(const Hallway& hallway, QString* error = nullptr);
    bool removeHallway(const QString& id, QString* error = nullptr);
    // Convenience: add an open hallway between two rooms. Returns its id, or
    // an empty string on failure.
    QString connectRooms(const QString& roomA, const QString& roomB, QString* error = nullptr);

    bool addRole(Role& role, QString* error = nullptr);
    bool updateRole(const Role& role, QString* error = nullptr);
    // Refused while any agent still has this role.
    bool removeRole(const QString& id, QString* error = nullptr);

    bool addAgent(Agent& agent, QString* error = nullptr);
    bool updateAgent(const Agent& agent, QString* error = nullptr);
    // Also unassigns the agent from its tasks.
    bool removeAgent(const QString& id, QString* error = nullptr);

    // createdAt/updatedAt are set to now if missing; updateTask refreshes updatedAt.
    bool addTask(Task& task, QString* error = nullptr);
    bool updateTask(const Task& task, QString* error = nullptr);
    bool removeTask(const QString& id, QString* error = nullptr);

    // Checks every rule across the whole workspace. Used after loading a file,
    // where entities arrive in bulk. Returns one message per problem.
    QStringList validate() const;

signals:
    void entityAdded(thunderhead::core::Workspace::EntityKind kind, const QString& id);
    void entityChanged(thunderhead::core::Workspace::EntityKind kind, const QString& id);
    void entityRemoved(thunderhead::core::Workspace::EntityKind kind, const QString& id);
    void nameChanged(const QString& name);
    void changed(); // after any of the above

private:
    friend class WorkspaceStore; // bulk-loads entities, then calls validate()

    QString checkRoom(const Room& room, bool isNew) const;
    QString checkHallway(const Hallway& hallway, bool isNew) const;
    QString checkRole(const Role& role, bool isNew) const;
    QString checkAgent(const Agent& agent, bool isNew) const;
    QString checkTask(const Task& task, bool isNew) const;

    void notify(
        void (Workspace::*signal)(EntityKind, const QString&), EntityKind kind, const QString& id);

    QString m_name;
    QList<Room> m_rooms;
    QList<Hallway> m_hallways;
    QList<Role> m_roles;
    QList<Agent> m_agents;
    QList<Task> m_tasks;
};

} // namespace thunderhead::core
