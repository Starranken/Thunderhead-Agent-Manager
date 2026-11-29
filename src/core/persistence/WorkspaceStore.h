#pragma once

#include <QString>
#include <QStringList>

#include <memory>

namespace thunderhead::core {

class Workspace;

// Reads and writes a workspace folder:
//
//   <dir>/workspace.json                  rooms, hallways, roles, agents
//   <dir>/projects/<room-id>/board.json   that room's tasks
//   <dir>/projects/<room-id>/memory.md    that project's running summary
//
// Every file is written atomically (to a temporary file, then renamed), and
// workspace.json is written last, so an interrupted save leaves the previous
// workspace.json in place. Folders of rooms that no longer exist are left
// alone (never deleted) and ignored on load.
class WorkspaceStore {
public:
    static constexpr int kFormatVersion = 1;
    static constexpr const char* kFormatName = "thunderhead-workspace";

    struct LoadResult {
        std::unique_ptr<Workspace> workspace; // null on failure
        QString error; // why it failed; empty on success
        bool ok() const { return workspace != nullptr; }
    };

    static LoadResult load(const QString& dir);
    static bool save(const Workspace& workspace, const QString& dir, QString* error = nullptr);

    // True if dir contains a workspace.json.
    static bool isWorkspaceDir(const QString& dir);

    // Where new workspaces go by default: <app data>/workspaces.
    static QString workspacesRoot();
    // A folder under workspacesRoot() for a workspace name, made safe for any OS.
    static QString defaultDirFor(const QString& workspaceName);

    static QString workspaceFile(const QString& dir);
    static QString projectDir(const QString& dir, const QString& roomId);
    static QString boardFile(const QString& dir, const QString& roomId);
    static QString memoryFile(const QString& dir, const QString& roomId);

    // Project memory. readMemory returns an empty string if the file does not exist.
    static QString readMemory(const QString& dir, const QString& roomId, QString* error = nullptr);
    static bool writeMemory(
        const QString& dir, const QString& roomId, const QString& text, QString* error = nullptr);
};

} // namespace thunderhead::core
