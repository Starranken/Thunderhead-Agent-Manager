#pragma once

#include <QHash>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLineEdit;

namespace thunderhead::core {
class ActivityMonitor;
class ApprovalQueue;
class ProviderRegistry;
class SpendLedger;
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
    void setSafetySources(core::ApprovalQueue* approvals, core::SpendLedger* ledger,
        const core::ProviderRegistry* providers);

    // The actions behind the buttons, callable directly (tests use them).
    void setState(const QString& agentId, int stateIndex);
    void moveAgent(const QString& agentId, const QString& roomId);
    void sendPacket(const QString& hallwayId, bool fromRoomA, int kindIndex);
    void appendOutput(const QString& agentId, const QString& text);
    QString addAgent(const QString& roleId);
    void demoStep(); // one random action
    // Fakes what agent runtimes will do in M4: ask for approval (sample
    // `which` of a few typical requests), or report a model call.
    QString requestApproval(const QString& agentId, int which);
    bool recordUsage(const QString& agentId);
    static constexpr int kSampleApprovals = 5;

    void setDemoRunning(bool running);
    bool isDemoRunning() const { return m_demoTimer.isActive(); }

private:
    void rebuildLists();
    QString currentAgentId() const;

    QPointer<core::Workspace> m_workspace;
    QPointer<core::ActivityMonitor> m_monitor;
    QPointer<WorldScene> m_scene;
    QPointer<core::ApprovalQueue> m_approvals;
    QPointer<core::SpendLedger> m_ledger;
    QPointer<const core::ProviderRegistry> m_providers;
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
    QComboBox* m_approvalSample = nullptr;
    QHash<QString, QString> m_myRequests; // approval id -> agent id
    QMetaObject::Connection m_decidedConnection;
    QTimer m_demoTimer;
};

} // namespace thunderhead::gui
