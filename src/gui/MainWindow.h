#pragma once

#include "core/runtime/ActivityMonitor.h"

#include <QMainWindow>

#include <memory>

class QDockWidget;
class QLabel;

namespace thunderhead::core {
class Workspace;
}

namespace thunderhead::gui {

class AgentInspector;
class DebugPanel;
class ProjectBoardWidget;
class WorldView;

// Top-level window: the world view in the centre, tool panels as docks around
// it, and the open workspace.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    WorldView* worldView() const { return m_worldView; }

    // Dock object names; stable because QSettings stores the layout under them.
    static constexpr const char* kChatDock = "dock.thunderheadChat";
    static constexpr const char* kInspectorDock = "dock.agentInspector";
    static constexpr const char* kBoardDock = "dock.projectBoard";
    static constexpr const char* kApprovalsDock = "dock.approvals";
    static constexpr const char* kSpendingDock = "dock.spending";
    static constexpr const char* kDebugDock = "dock.debug";

    core::ActivityMonitor* activityMonitor() { return &m_activity; }
    AgentInspector* agentInspector() const { return m_inspector; }
    ProjectBoardWidget* projectBoard() const { return m_board; }
    DebugPanel* debugPanel() const { return m_debugPanel; }

    void restoreLayout();
    void saveLayout() const;

    // ---- Workspace. These do no prompting, so tests and scripts can use them;
    // the File menu wraps them with dialogs.
    const core::Workspace* workspace() const { return m_workspace.get(); }
    core::Workspace* workspace() { return m_workspace.get(); }
    QString workspaceDir() const { return m_workspaceDir; }
    bool isWorkspaceModified() const { return m_modified; }

    // Creates a workspace in dir (which must not already hold one), saves it,
    // and makes it current. With example = true it is the example workspace.
    bool createWorkspace(const QString& name, const QString& dir, bool example, QString* error);
    bool openWorkspace(const QString& dir, QString* error);
    bool saveWorkspace(QString* error);

    // Reopens the workspace used last time; if there is none (or it can no
    // longer be opened) creates "My Workspace" in the default location.
    void openStartupWorkspace();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    QDockWidget* addPanelDock(
        const char* objectName, const QString& title, QWidget* content, Qt::DockWidgetArea area);
    void createMenus();
    void showAbout();

    // File menu actions (interactive).
    void newWorkspaceInteractive(bool example);
    void openWorkspaceInteractive();
    void saveWorkspaceInteractive();
    // Asks to save unsaved changes. Returns false if the user cancelled.
    bool confirmDiscardOrSave();

    void setWorkspace(std::unique_ptr<core::Workspace> workspace, const QString& dir);
    void attachPanels();
    void detachPanels();
    void setModified(bool modified);
    void updateWindowTitle();
    void updateSummary();
    void rememberWorkspaceDir(const QString& dir) const;

    // Runtime state of the agents. Child widgets are deleted after the
    // members, so the destructor detaches them from this and the workspace.
    core::ActivityMonitor m_activity;

    WorldView* m_worldView = nullptr;
    AgentInspector* m_inspector = nullptr;
    ProjectBoardWidget* m_board = nullptr;
    DebugPanel* m_debugPanel = nullptr;
    QList<QDockWidget*> m_docks;
    QLabel* m_summaryLabel = nullptr;
    QAction* m_saveAction = nullptr;

    std::unique_ptr<core::Workspace> m_workspace;
    QString m_workspaceDir;
    bool m_modified = false;
};

} // namespace thunderhead::gui
