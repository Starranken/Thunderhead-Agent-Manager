#pragma once

#include "core/runtime/ActivityMonitor.h"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPointer>

namespace thunderhead::core {

class SafetySwitch;
class Workspace;

// One thing sent along the hallways.
struct HallwayEvent {
    enum class Status {
        Delivered, // waiting in the receiving room
        Read, // handed to an agent in the receiving room
        Vetoed, // blocked by the Thunderhead before anyone read it
    };

    QString id;
    QString senderId; // an agent id, or the Thunderhead's room id
    QString fromRoomId;
    QString toRoomId;
    TrafficKind kind = TrafficKind::Message;
    QString text; // the message, or a description of the transfer
    QDateTime at; // UTC
    Status status = Status::Delivered;
    QString note; // why it was vetoed

    // One line for logs and the Thunderhead's digest.
    QString describe(const Workspace& workspace) const;
};

// Carries messages between rooms (option (b): teams talk directly, the
// Thunderhead sees everything and can veto).
//
// A message travels from the sender's room along open hallways to the
// receiving room, where it waits until an agent there starts its next task
// (the task prompt includes it). Each hop is animated on the hallway. The
// Thunderhead gets messages sent to its room at once; the rest are rolled
// into a digest for its next turn, and it can veto a message nobody has read
// yet. Agent moves are logged (and animated) as transfers.
//
// File transfers between projects come later; v1 carries text.
class MessageBus : public QObject {
    Q_OBJECT
public:
    static constexpr int kMaxTextChars = 4000;
    static constexpr int kLogCap = 200;

    MessageBus(Workspace& workspace, ActivityMonitor* monitor, const SafetySwitch* safety,
        QObject* parent = nullptr);

    // Sends a message. Returns its id, or an empty string (and why) if it
    // cannot be sent: unknown sender or room, no open route, paused, empty.
    QString send(
        const QString& senderId, const QString& toRoomId, const QString& text, QString* error);
    // Records (and animates) an agent moving from one room to another.
    void reportTransfer(const QString& agentId, const QString& fromRoomId, const QString& toRoomId);
    // Blocks a message that has not been read yet.
    bool veto(const QString& eventId, const QString& reason, QString* error);

    // Messages waiting in a room, oldest first; they are marked read.
    QList<HallwayEvent> takeInbox(const QString& roomId);
    QList<HallwayEvent> inbox(const QString& roomId) const;
    // Events the Thunderhead has not been shown yet (traffic between teams;
    // not its own messages or those sent to it), oldest first.
    QList<HallwayEvent> takeDigest();

    const HallwayEvent* event(const QString& id) const;
    const QList<HallwayEvent>& log() const { return m_log; } // oldest first
    void clear();

signals:
    void sent(const thunderhead::core::HallwayEvent& event);
    void vetoed(const thunderhead::core::HallwayEvent& event);

private:
    void animate(const QStringList& route, TrafficKind kind);
    void append(const HallwayEvent& event);

    Workspace& m_workspace;
    QPointer<ActivityMonitor> m_monitor;
    const SafetySwitch* m_safety;
    QList<HallwayEvent> m_log;
    QStringList m_undigested; // event ids
};

} // namespace thunderhead::core
