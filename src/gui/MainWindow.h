#pragma once

#include "core/providers/ModelCatalog.h"
#include "core/providers/ProviderHealth.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/runtime/RuntimeManager.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/secrets/SecretStore.h"
#include "core/spending/SpendLedger.h"
#include "core/thunderhead/Thunderhead.h"

#include <QMainWindow>

#include <memory>

class QDockWidget;
class QLabel;

namespace thunderhead::core {
class Workspace;
}

namespace thunderhead::gui {

class AgentInspector;
class ApprovalPanel;
class SpendingView;
class DebugPanel;
class ProjectBoardWidget;
class ThunderheadChat;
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
    ApprovalPanel* approvalPanel() const { return m_approvalPanel; }
    SpendingView* spendingView() const { return m_spendingView; }
    ThunderheadChat* chatPanel() const { return m_chatPanel; }

    core::SafetySwitch* safetySwitch() { return &m_safety; }
    core::ApprovalQueue* approvalQueue() { return &m_approvals; }
    core::SpendLedger* spendLedger() { return &m_ledger; }
    core::ProviderRegistry* providerRegistry() { return &m_providers; }
    core::ModelCatalog* modelCatalog() { return &m_catalog; }
    core::ProviderHealth* providerHealth() const { return m_health.get(); }
    core::SecretStore* secretStore() const { return m_secrets.get(); }
    core::RuntimeManager* runtimeManager() const { return m_runtime.get(); }
    // The open workspace's Thunderhead (null without a workspace).
    core::Thunderhead* thunderhead() const { return m_thunderhead.get(); }
    // The model the Thunderhead runs on (Settings → Thunderhead Model).
    static QString thunderheadModel();
    void setSecretStore(std::unique_ptr<core::SecretStore> store); // tests use a memory store
    // A permission enforcer for the open workspace (null without one).
    std::unique_ptr<core::PermissionEnforcer> makeEnforcer() const
    {
        return m_workspace
            ? std::make_unique<core::PermissionEnforcer>(*m_workspace, &m_safety, &m_ledger)
            : nullptr;
    }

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
    void createSafetyToolbar();
    void showProviderSettings();
    void chooseThunderheadModel();
    void showModels();
    void editAgentInteractive(const QString& agentId);
    void newAgentInteractive(const QString& roomId);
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
    core::SafetySwitch m_safety;
    core::ApprovalQueue m_approvals;
    core::SpendLedger m_ledger;
    core::ProviderRegistry m_providers;
    core::ModelCatalog m_catalog;
    std::unique_ptr<core::SecretStore> m_secrets;
    std::unique_ptr<core::ProviderHealth> m_health; // uses the secret store

    WorldView* m_worldView = nullptr;
    AgentInspector* m_inspector = nullptr;
    ProjectBoardWidget* m_board = nullptr;
    DebugPanel* m_debugPanel = nullptr;
    ApprovalPanel* m_approvalPanel = nullptr;
    SpendingView* m_spendingView = nullptr;
    ThunderheadChat* m_chatPanel = nullptr;
    QAction* m_pauseAction = nullptr;
    QLabel* m_pausedLabel = nullptr;
    QList<QDockWidget*> m_docks;
    QLabel* m_summaryLabel = nullptr;
    QAction* m_saveAction = nullptr;

    std::unique_ptr<core::Workspace> m_workspace;
    // Runs agents on the open workspace's tasks; replaced with the workspace.
    std::unique_ptr<core::RuntimeManager> m_runtime;
    // The Thunderhead and its MCP server; replaced with the workspace, and
    // destroyed before the runtime manager.
    std::unique_ptr<core::Thunderhead> m_thunderhead;
    QString m_workspaceDir;
    bool m_modified = false;
};

} // namespace thunderhead::gui
