#pragma once

#include <QHash>
#include <QMetaType>
#include <QObject>
#include <QStringList>

namespace thunderhead::core {

// What an agent is doing right now. Runtime only: never saved, and every
// agent starts Idle when a workspace opens.
enum class AgentState {
    Idle,
    Walking, // moving between rooms (shown by the world view while it animates a move)
    Thinking, // waiting for its model to answer
    Working, // running a tool
    Communicating, // talking to another agent or room
    Queued, // waiting for a busy provider
    WaitingApproval, // blocked until the user approves something
    Error,
};

const QList<AgentState>& allAgentStates();
QString nameOf(AgentState state); // stable machine name, e.g. "waiting_approval"
QString displayName(AgentState state); // translated, e.g. "Waiting for approval"
bool fromName(const QString& name, AgentState* out);

// What travels down a hallway.
enum class TrafficKind {
    Message,
    Artifact, // a file or other work product
    AgentTransfer, // an agent moving to another room
};

QString displayName(TrafficKind kind);

struct AgentActivity {
    AgentState state = AgentState::Idle;
    QString detail; // short description, e.g. "Running pytest"
    QStringList recentOutput; // newest last, capped at ActivityMonitor::kOutputLineCap
};

// The live, in-memory record of what every agent is doing, and of traffic on
// the hallways. Agent runtimes (M4) and the message bus (M5) report here; the
// world view and the agent inspector listen. The debug panel can drive it
// directly, which is how the GUI is tested without any AI.
class ActivityMonitor : public QObject {
    Q_OBJECT
public:
    static constexpr int kOutputLineCap = 500;

    explicit ActivityMonitor(QObject* parent = nullptr);

    AgentActivity activity(const QString& agentId) const; // Idle if never reported

    void setState(const QString& agentId, AgentState state, const QString& detail = {});
    // Splits text into lines and keeps the newest kOutputLineCap lines.
    void appendOutput(const QString& agentId, const QString& text);
    void reportTraffic(const QString& hallwayId, const QString& fromRoomId, TrafficKind kind);

    void forgetAgent(const QString& agentId);
    void clear(); // e.g. when another workspace opens

signals:
    void stateChanged(
        const QString& agentId, thunderhead::core::AgentState state, const QString& detail);
    void outputAppended(const QString& agentId, const QString& text);
    void trafficReported(
        const QString& hallwayId, const QString& fromRoomId, thunderhead::core::TrafficKind kind);
    void cleared();

private:
    QHash<QString, AgentActivity> m_activities;
};

} // namespace thunderhead::core

Q_DECLARE_METATYPE(thunderhead::core::AgentState)
Q_DECLARE_METATYPE(thunderhead::core::TrafficKind)
