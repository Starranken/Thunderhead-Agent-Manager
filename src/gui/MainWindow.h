#pragma once

#include <QMainWindow>

class QDockWidget;

namespace thunderhead::gui {

class WorldView;

// Top-level window: the world view in the centre, tool panels as docks around it.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);

    WorldView* worldView() const { return m_worldView; }

    // Dock object names; stable because QSettings stores the layout under them.
    static constexpr const char* kChatDock = "dock.thunderheadChat";
    static constexpr const char* kInspectorDock = "dock.agentInspector";
    static constexpr const char* kBoardDock = "dock.projectBoard";
    static constexpr const char* kApprovalsDock = "dock.approvals";
    static constexpr const char* kSpendingDock = "dock.spending";

    void restoreLayout();
    void saveLayout() const;

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    QDockWidget* addPanelDock(
        const char* objectName, const QString& title, QWidget* content, Qt::DockWidgetArea area);
    void createMenus();
    void showAbout();

    WorldView* m_worldView = nullptr;
    QList<QDockWidget*> m_docks;
};

} // namespace thunderhead::gui
