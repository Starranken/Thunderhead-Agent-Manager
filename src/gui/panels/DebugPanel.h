#pragma once

#include <QPointer>
#include <QTimer>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLineEdit;

namespace thunderhead::core {
class ActivityMonitor;
class Workspace;
} // namespace thunderhead::core

namespace thunderhead::gui {

class WorldScene;

// Drives the world by hand, without any AI: set agent states, move agents,
// send packets down hallways, print output, add agents, or let "demo mode"
// do all of it at random. Used to test and show off the GUI.
class DebugPanel : public QWidget {
    Q_OBJECT
public:
    explicit DebugPanel(QWidget* parent = nullptr);

    void setSources(core::Workspace* workspace, core::ActivityMonitor* monitor, WorldScene* scene);

    // The actions behind the buttons, callable directly (tests use them).
    void setState(const QString& agentId, int stateIndex);
    void moveAgent(const QString& agentId, const QString& roomId);
    void sendPacket(const QString& hallwayId, bool fromRoomA, int kindIndex);
    void appendOutput(const QString& agentId, const QString& text);
    QString addAgent(const QString& roleId);
    void demoStep(); // one random action

    void setDemoRunning(bool running);
    bool isDemoRunning() const { return m_demoTimer.isActive(); }

private:
    void rebuildLists();
    QString currentAgentId() const;

    QPointer<core::Workspace> m_workspace;
    QPointer<core::ActivityMonitor> m_monitor;
    QPointer<WorldScene> m_scene;
    QList<QMetaObject::Connection> m_connections;

    QComboBox* m_agent = nullptr;
    QComboBox* m_room = nullptr;
    QComboBox* m_hallway = nullptr;
    QComboBox* m_direction = nullptr;
    QComboBox* m_kind = nullptr;
    QComboBox* m_role = nullptr;
    QLineEdit* m_output = nullptr;
    QCheckBox* m_ambient = nullptr;
    QCheckBox* m_demo = nullptr;
    QTimer m_demoTimer;
};

} // namespace thunderhead::gui
