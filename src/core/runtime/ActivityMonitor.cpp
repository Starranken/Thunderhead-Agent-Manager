#include "core/runtime/ActivityMonitor.h"

#include <QCoreApplication>

namespace thunderhead::core {

namespace {

struct StateInfo {
    AgentState state;
    const char* name;
    const char* display;
};

// Display strings are marked for translation with QT_TRANSLATE_NOOP and
// translated when shown.
constexpr StateInfo kStates[] = {
    { AgentState::Idle, "idle", QT_TRANSLATE_NOOP("AgentState", "Idle") },
    { AgentState::Walking, "walking", QT_TRANSLATE_NOOP("AgentState", "Walking") },
    { AgentState::Thinking, "thinking", QT_TRANSLATE_NOOP("AgentState", "Thinking") },
    { AgentState::Working, "working", QT_TRANSLATE_NOOP("AgentState", "Working") },
    { AgentState::Communicating, "communicating",
        QT_TRANSLATE_NOOP("AgentState", "Communicating") },
    { AgentState::Queued, "queued", QT_TRANSLATE_NOOP("AgentState", "Queued") },
    { AgentState::WaitingApproval, "waiting_approval",
        QT_TRANSLATE_NOOP("AgentState", "Waiting for approval") },
    { AgentState::Error, "error", QT_TRANSLATE_NOOP("AgentState", "Error") },
};

const StateInfo& infoFor(AgentState state)
{
    for (const StateInfo& info : kStates) {
        if (info.state == state)
            return info;
    }
    Q_ASSERT_X(false, "infoFor", "agent state missing from table");
    return kStates[0];
}

} // namespace

const QList<AgentState>& allAgentStates()
{
    static const QList<AgentState> states = [] {
        QList<AgentState> list;
        for (const StateInfo& info : kStates)
            list << info.state;
        return list;
    }();
    return states;
}

QString nameOf(AgentState state)
{
    return QString::fromLatin1(infoFor(state).name);
}

QString displayName(AgentState state)
{
    return QCoreApplication::translate("AgentState", infoFor(state).display);
}

bool fromName(const QString& name, AgentState* out)
{
    for (const StateInfo& info : kStates) {
        if (name == QLatin1String(info.name)) {
            *out = info.state;
            return true;
        }
    }
    return false;
}

QString displayName(TrafficKind kind)
{
    switch (kind) {
    case TrafficKind::Message:
        return QCoreApplication::translate("TrafficKind", "Message");
    case TrafficKind::Artifact:
        return QCoreApplication::translate("TrafficKind", "Artifact");
    case TrafficKind::AgentTransfer:
        return QCoreApplication::translate("TrafficKind", "Agent transfer");
    }
    return {};
}

ActivityMonitor::ActivityMonitor(QObject* parent)
    : QObject(parent)
{
}

AgentActivity ActivityMonitor::activity(const QString& agentId) const
{
    return m_activities.value(agentId);
}

void ActivityMonitor::setState(const QString& agentId, AgentState state, const QString& detail)
{
    AgentActivity& a = m_activities[agentId];
    if (a.state == state && a.detail == detail)
        return;
    a.state = state;
    a.detail = detail;
    emit stateChanged(agentId, state, detail);
}

void ActivityMonitor::appendOutput(const QString& agentId, const QString& text)
{
    QStringList lines = text.split(QLatin1Char('\n'));
    if (lines.size() > 1 && lines.constLast().isEmpty())
        lines.removeLast(); // a trailing newline does not make an empty line

    QStringList& output = m_activities[agentId].recentOutput;
    output.append(lines);
    if (output.size() > kOutputLineCap)
        output.erase(output.begin(), output.begin() + (output.size() - kOutputLineCap));
    emit outputAppended(agentId, lines.join(QLatin1Char('\n')));
}

void ActivityMonitor::reportTraffic(
    const QString& hallwayId, const QString& fromRoomId, TrafficKind kind)
{
    emit trafficReported(hallwayId, fromRoomId, kind);
}

void ActivityMonitor::forgetAgent(const QString& agentId)
{
    m_activities.remove(agentId);
}

void ActivityMonitor::clear()
{
    m_activities.clear();
    emit cleared();
}

} // namespace thunderhead::core
