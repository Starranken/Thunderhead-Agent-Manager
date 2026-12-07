#pragma once

// Value types for everything a workspace contains. These are plain data:
// the Workspace class owns them and enforces the rules that tie them together
// (see Workspace.h); WorkspaceStore turns them into JSON and back.

#include <QDateTime>
#include <QPoint>
#include <QString>
#include <QStringList>

namespace thunderhead::core {

// A new random identifier (UUID without braces).
QString newId();

// Ids are used in file names, so they are limited to 1-64 characters from
// [A-Za-z0-9_-]. Anything else (such as "../") is rejected.
bool isValidId(const QString& id);

// ---------------------------------------------------------------- Rooms

enum class RoomKind {
    Thunderhead, // the central room; exactly one per workspace, never removed
    Project, // one room = one project = one team
};

enum class LocationKind {
    Local, // a folder on this machine (v1)
    GitHub, // a GitHub repository (later)
    Cloud, // a cloud service (later)
};

struct ProjectLocation {
    LocationKind kind = LocationKind::Local;
    QString path; // folder path or URL; empty = not chosen yet

    bool operator==(const ProjectLocation&) const = default;
};

struct Room {
    QString id;
    QString name;
    RoomKind kind = RoomKind::Project;
    QString description; // the project's goal, in a sentence or two
    ProjectLocation location;
    QPoint position; // layout position in tiles; the Thunderhead room sits at (0, 0)

    bool operator==(const Room&) const = default;
};

// ---------------------------------------------------------------- Hallways

// A two-way connection between two rooms. Rooms branch off other rooms
// through hallways; there are no rooms inside rooms.
struct Hallway {
    QString id;
    QString roomA;
    QString roomB;
    bool open = true; // the Thunderhead can close a hallway to stop traffic

    bool connects(const QString& a, const QString& b) const
    {
        return (roomA == a && roomB == b) || (roomA == b && roomB == a);
    }
    bool touches(const QString& roomId) const { return roomA == roomId || roomB == roomId; }

    bool operator==(const Hallway&) const = default;
};

// ---------------------------------------------------------------- Agents

struct Role {
    QString id;
    QString name; // e.g. "Coder"
    QString systemPrompt;
    QStringList defaultTools;

    bool operator==(const Role&) const = default;
};

// Which provider runs the agent, and with which model.
struct ProviderBinding {
    QString providerId; // e.g. "claude-code", "ollama", "polystrata"
    QString model; // provider-specific model name; empty = provider default

    bool operator==(const ProviderBinding&) const = default;
};

// What an agent may do. Set by the Thunderhead, enforced by the application
// (PermissionEnforcer, M3). Empty lists mean "nothing" — access is opt-in.
struct PermissionProfile {
    QStringList allowedPaths; // folders the agent may read and write
    QStringList allowedCommands; // command names runnable without approval
    QStringList allowedHosts; // network hosts the agent may reach
    QStringList gitActions; // subset of knownGitActions()
    double spendLimitUsd
        = 0.0; // paid usage per day (local time) allowed without approval; 0 = none

    static const QStringList& knownGitActions();

    bool operator==(const PermissionProfile&) const = default;
};

struct Agent {
    QString id;
    QString name;
    QString roleId;
    ProviderBinding provider;
    QString roomId; // the room the agent is in now; agents move between rooms
    PermissionProfile permissions;
    QStringList skillTags; // what the agent is good at, for the Thunderhead's choices

    bool operator==(const Agent&) const = default;
};

// ---------------------------------------------------------------- Tasks

enum class TaskStatus {
    Backlog,
    Todo,
    InProgress,
    Review,
    Done,
    Blocked,
};

struct Task {
    QString id;
    QString roomId; // the project room whose board holds this task
    QString title;
    QString description;
    QString assigneeId; // agent id; empty = unassigned
    TaskStatus status = TaskStatus::Backlog;
    QString resultSummary; // filled in when the task finishes
    // Tasks that must be done first (any room). With startWhenReady, the app
    // starts this one by itself as soon as they are done (a chain).
    QStringList dependsOn;
    bool startWhenReady = false;
    QDateTime createdAt; // UTC
    QDateTime updatedAt; // UTC

    bool operator==(const Task&) const = default;
};

// ---------------------------------------------------------------- Enum names
// Stable strings used in files. Never rename an existing value.

QString nameOf(RoomKind kind);
QString nameOf(LocationKind kind);
QString nameOf(TaskStatus status);

// Return false (leaving *out untouched) for an unknown name.
bool fromName(const QString& name, RoomKind* out);
bool fromName(const QString& name, LocationKind* out);
bool fromName(const QString& name, TaskStatus* out);

} // namespace thunderhead::core
