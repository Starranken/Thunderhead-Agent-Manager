#pragma once

#include "core/runtime/ActivityMonitor.h"

#include <QGraphicsObject>

namespace thunderhead::gui {

// The Thunderhead itself: a storm cloud floating over its console in the
// middle of the central room. It blinks and bobs; lightning flickers while it
// thinks or works. Its state comes from the activity monitor under the id
// Workspace::thunderheadRoomId() (reported by the Thunderhead controller, M5).
class ThunderheadSprite : public QGraphicsObject {
    Q_OBJECT
public:
    explicit ThunderheadSprite(QGraphicsItem* parent = nullptr);

    core::AgentState activityState() const { return m_state; }
    void setActivityState(core::AgentState state);
    void advance(int ms);

    QRectF boundingRect() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;

signals:
    void clicked();

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

private:
    core::AgentState m_state = core::AgentState::Idle;
    qint64 m_elapsedMs = 0;
};

} // namespace thunderhead::gui
