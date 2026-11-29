#pragma once

#include "core/model/Entities.h"
#include "core/runtime/ActivityMonitor.h"

#include <QGraphicsObject>
#include <QList>

namespace thunderhead::gui {

// One agent's character. It shows the agent's activity state as an
// animation, walks along waypoints when it changes rooms, and reports clicks.
class AgentSprite : public QGraphicsObject {
    Q_OBJECT
public:
    explicit AgentSprite(const core::Agent& agent, QGraphicsItem* parent = nullptr);

    QString agentId() const { return m_agent.id; }
    const core::Agent& agent() const { return m_agent; }
    void setAgent(const core::Agent& agent);

    // The room the character is shown in (its destination while walking).
    QString displayedRoomId() const { return m_displayedRoomId; }
    void setDisplayedRoomId(const QString& roomId) { m_displayedRoomId = roomId; }

    core::AgentState activityState() const { return m_state; }
    void setActivityState(core::AgentState state);
    // What the sprite is animating now: Walking while it moves, otherwise
    // the activity state.
    core::AgentState visualState() const;

    // Walk through these points (scene coordinates), in order.
    void walkTo(const QList<QPointF>& waypoints);
    // Jump straight to a point, abandoning any walk.
    void placeAt(const QPointF& point);
    // Changes where an ongoing walk ends, keeping the route there.
    void setFinalWaypoint(const QPointF& point);
    bool isWalking() const { return !m_waypoints.isEmpty(); }
    QPointF destination() const;

    void setSelected(bool selected);
    bool isSelectedAgent() const { return m_selected; }

    void advance(int ms);

    QRectF boundingRect() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;

    static constexpr qreal kWalkSpeed = 80.0; // pixels per second (5 tiles)

signals:
    void clicked(const QString& agentId);
    void arrived(const QString& agentId);

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

private:
    core::Agent m_agent;
    QString m_displayedRoomId;
    core::AgentState m_state = core::AgentState::Idle;
    QList<QPointF> m_waypoints;
    qint64 m_elapsedMs = 0;
    bool m_selected = false;
    bool m_facingLeft = false;
};

} // namespace thunderhead::gui
