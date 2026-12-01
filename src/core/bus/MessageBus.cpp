#include "core/bus/MessageBus.h"

#include "core/model/Topology.h"
#include "core/model/Workspace.h"
#include "core/safety/PermissionEnforcer.h"

namespace thunderhead::core {

namespace {

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

QString senderName(const Workspace& ws, const QString& id)
{
    if (id == Workspace::thunderheadRoomId())
        return MessageBus::tr("The Thunderhead");
    const Agent* agent = ws.agent(id);
    return agent ? agent->name : id;
}

QString roomName(const Workspace& ws, const QString& id)
{
    const Room* room = ws.room(id);
    return room ? room->name : id;
}

} // namespace

QString HallwayEvent::describe(const Workspace& workspace) const
{
    const QString from = roomName(workspace, fromRoomId);
    const QString to = roomName(workspace, toRoomId);
    switch (kind) {
    case TrafficKind::AgentTransfer:
        return MessageBus::tr("%1 moved from %2 to %3")
            .arg(senderName(workspace, senderId), from, to);
    case TrafficKind::Artifact:
    case TrafficKind::Message:
        break;
    }
    QString line = MessageBus::tr("[%1] %2 (%3) → %4: %5")
                       .arg(id.left(8), senderName(workspace, senderId), from, to, text);
    if (status == Status::Vetoed)
        line += MessageBus::tr(" [vetoed%1]")
                    .arg(note.isEmpty() ? QString() : QStringLiteral(": ") + note);
    return line;
}

MessageBus::MessageBus(
    Workspace& workspace, ActivityMonitor* monitor, const SafetySwitch* safety, QObject* parent)
    : QObject(parent)
    , m_workspace(workspace)
    , m_monitor(monitor)
    , m_safety(safety)
{
}

QString MessageBus::send(
    const QString& senderId, const QString& toRoomId, const QString& text, QString* error)
{
    if (m_safety && m_safety->isPaused()) {
        fail(error, tr("All agents are paused."));
        return {};
    }
    const QString body = text.trimmed();
    if (body.isEmpty()) {
        fail(error, tr("The message is empty."));
        return {};
    }
    QString fromRoom;
    if (senderId == Workspace::thunderheadRoomId()) {
        fromRoom = Workspace::thunderheadRoomId();
    } else if (const Agent* agent = m_workspace.agent(senderId)) {
        fromRoom = agent->roomId;
    } else {
        fail(error, tr("Unknown sender \"%1\".").arg(senderId));
        return {};
    }
    if (!m_workspace.room(toRoomId)) {
        fail(error, tr("There is no room \"%1\".").arg(toRoomId));
        return {};
    }
    const QStringList route = roomRoute(m_workspace, fromRoom, toRoomId);
    if (route.isEmpty()) {
        fail(error,
            tr("There is no open hallway route from %1 to %2.")
                .arg(roomName(m_workspace, fromRoom), roomName(m_workspace, toRoomId)));
        return {};
    }

    HallwayEvent event;
    event.id = newId();
    event.senderId = senderId;
    event.fromRoomId = fromRoom;
    event.toRoomId = toRoomId;
    event.kind = TrafficKind::Message;
    event.text = body.left(kMaxTextChars);
    event.at = QDateTime::currentDateTimeUtc();
    // Messages to or from the Thunderhead are not news to it.
    const bool involvesThunderhead
        = senderId == Workspace::thunderheadRoomId() || toRoomId == Workspace::thunderheadRoomId();
    append(event);
    if (!involvesThunderhead)
        m_undigested << event.id;
    animate(route, TrafficKind::Message);
    emit sent(event);
    return event.id;
}

void MessageBus::reportTransfer(
    const QString& agentId, const QString& fromRoomId, const QString& toRoomId)
{
    HallwayEvent event;
    event.id = newId();
    event.senderId = agentId;
    event.fromRoomId = fromRoomId;
    event.toRoomId = toRoomId;
    event.kind = TrafficKind::AgentTransfer;
    event.at = QDateTime::currentDateTimeUtc();
    event.status = HallwayEvent::Status::Read; // nothing to deliver
    append(event);
    animate(roomRoute(m_workspace, fromRoomId, toRoomId), TrafficKind::AgentTransfer);
    emit sent(event);
}

bool MessageBus::veto(const QString& eventId, const QString& reason, QString* error)
{
    for (HallwayEvent& event : m_log) {
        if (event.id != eventId && event.id.left(8) != eventId)
            continue;
        if (event.kind != TrafficKind::Message)
            return fail(error, tr("Only messages can be vetoed."));
        if (event.status == HallwayEvent::Status::Vetoed)
            return fail(error, tr("That message was already vetoed."));
        if (event.status == HallwayEvent::Status::Read)
            return fail(
                error, tr("An agent has already read that message; it cannot be recalled."));
        event.status = HallwayEvent::Status::Vetoed;
        event.note = reason.trimmed();
        emit vetoed(event);
        return true;
    }
    return fail(error, tr("There is no message \"%1\".").arg(eventId));
}

QList<HallwayEvent> MessageBus::inbox(const QString& roomId) const
{
    QList<HallwayEvent> waiting;
    for (const HallwayEvent& event : m_log) {
        if (event.toRoomId == roomId && event.kind == TrafficKind::Message
            && event.status == HallwayEvent::Status::Delivered)
            waiting << event;
    }
    return waiting;
}

QList<HallwayEvent> MessageBus::takeInbox(const QString& roomId)
{
    QList<HallwayEvent> waiting;
    for (HallwayEvent& event : m_log) {
        if (event.toRoomId == roomId && event.kind == TrafficKind::Message
            && event.status == HallwayEvent::Status::Delivered) {
            event.status = HallwayEvent::Status::Read;
            waiting << event;
        }
    }
    return waiting;
}

QList<HallwayEvent> MessageBus::takeDigest()
{
    QList<HallwayEvent> digest;
    for (const QString& id : std::as_const(m_undigested)) {
        if (const HallwayEvent* e = event(id))
            digest << *e;
    }
    m_undigested.clear();
    return digest;
}

const HallwayEvent* MessageBus::event(const QString& id) const
{
    for (const HallwayEvent& e : m_log) {
        if (e.id == id)
            return &e;
    }
    return nullptr;
}

void MessageBus::clear()
{
    m_log.clear();
    m_undigested.clear();
}

void MessageBus::append(const HallwayEvent& event)
{
    m_log << event;
    while (m_log.size() > kLogCap) {
        m_undigested.removeAll(m_log.first().id);
        m_log.removeFirst();
    }
}

void MessageBus::animate(const QStringList& route, TrafficKind kind)
{
    if (!m_monitor)
        return;
    for (qsizetype i = 0; i + 1 < route.size(); ++i) {
        const QString hallway = hallwayBetween(m_workspace, route.at(i), route.at(i + 1));
        if (!hallway.isEmpty())
            m_monitor->reportTraffic(hallway, route.at(i), kind);
    }
}

} // namespace thunderhead::core
