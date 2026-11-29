#include "gui/world/AgentSprite.h"

#include "gui/world/PixelArt.h"

#include <QCursor>
#include <QGraphicsSceneMouseEvent>
#include <QLineF>
#include <QPainter>

namespace thunderhead::gui {

using namespace pixel;
using core::AgentState;

AgentSprite::AgentSprite(const core::Agent& agent, QGraphicsItem* parent)
    : QGraphicsObject(parent)
    , m_agent(agent)
    , m_displayedRoomId(agent.roomId)
{
    setZValue(10); // above rooms and hallways
    setCursor(Qt::PointingHandCursor);
    setToolTip(agent.name);
}

void AgentSprite::setAgent(const core::Agent& agent)
{
    m_agent = agent;
    setToolTip(agent.name);
    update();
}

void AgentSprite::setActivityState(AgentState state)
{
    if (state == m_state)
        return;
    m_state = state;
    m_elapsedMs = 0; // start the new animation from its first frame
    update();
}

AgentState AgentSprite::visualState() const
{
    return isWalking() ? AgentState::Walking : m_state;
}

void AgentSprite::walkTo(const QList<QPointF>& waypoints)
{
    m_waypoints = waypoints;
    update();
}

void AgentSprite::placeAt(const QPointF& point)
{
    m_waypoints.clear();
    setPos(point);
    update();
}

void AgentSprite::setFinalWaypoint(const QPointF& point)
{
    if (m_waypoints.isEmpty())
        m_waypoints << point;
    else
        m_waypoints.last() = point;
}

QPointF AgentSprite::destination() const
{
    return m_waypoints.isEmpty() ? pos() : m_waypoints.constLast();
}

void AgentSprite::setSelected(bool selected)
{
    if (selected == m_selected)
        return;
    m_selected = selected;
    update();
}

void AgentSprite::advance(int ms)
{
    m_elapsedMs += ms;
    if (!m_waypoints.isEmpty()) {
        qreal budget = kWalkSpeed * ms / 1000.0;
        QPointF at = pos();
        while (budget > 0 && !m_waypoints.isEmpty()) {
            const QLineF leg(at, m_waypoints.constFirst());
            if (leg.dx() != 0)
                m_facingLeft = leg.dx() < 0;
            if (leg.length() <= budget) {
                budget -= leg.length();
                at = m_waypoints.takeFirst();
            } else {
                at = leg.pointAt(budget / leg.length());
                budget = 0;
            }
        }
        setPos(at);
        if (m_waypoints.isEmpty())
            emit arrived(m_agent.id);
    }
    update();
}

QRectF AgentSprite::boundingRect() const
{
    // Sprite above the feet, name label below, plus room for the selection ring.
    return QRectF(
        -kSpriteWidth / 2.0 - 12, -kSpriteHeight - 2, kSpriteWidth + 24, kSpriteHeight + 12);
}

void AgentSprite::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
    painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
    const QColor bodyColor = roleColor(m_agent.roleId);
    const Animation& animation = agentAnimation(visualState(), bodyColor);
    const QPixmap& frame = animation.frameAt(m_elapsedMs);
    const QRectF target(-kSpriteWidth / 2.0, -kSpriteHeight, kSpriteWidth, kSpriteHeight);

    // Shadow under the feet.
    painter->fillRect(QRectF(-5, -2, 10, 2), QColor(0, 0, 0, 90));

    if (m_selected) {
        painter->fillRect(QRectF(-8, -1, 16, 1), palette::selection);
        painter->fillRect(QRectF(-9, -3, 1, 2), palette::selection);
        painter->fillRect(QRectF(8, -3, 1, 2), palette::selection);
    }

    if (m_facingLeft) {
        painter->save();
        painter->scale(-1, 1);
        painter->drawPixmap(target, frame, frame.rect());
        painter->restore();
    } else {
        painter->drawPixmap(target, frame, frame.rect());
    }

    painter->setFont(labelFont(5));
    painter->setPen(m_selected ? palette::selection : palette::label);
    painter->drawText(QRectF(-20, 1, 40, 8), Qt::AlignHCenter | Qt::AlignTop, m_agent.name);
}

void AgentSprite::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    event->accept(); // claim the press so the room underneath does not start a drag
}

void AgentSprite::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    if (event->button() == Qt::LeftButton)
        emit clicked(m_agent.id);
}

} // namespace thunderhead::gui
