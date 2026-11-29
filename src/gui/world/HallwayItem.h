#pragma once

#include "core/model/Entities.h"
#include "core/runtime/ActivityMonitor.h"

#include <QGraphicsObject>
#include <QPolygonF>

namespace thunderhead::gui {

// A corridor between two rooms, drawn as an L-shaped path between their
// doors, with data packets travelling along it. Packets are part of the
// item (not separate items) so a busy hallway stays cheap to draw.
class HallwayItem : public QGraphicsObject {
    Q_OBJECT
public:
    explicit HallwayItem(const core::Hallway& hallway, QGraphicsItem* parent = nullptr);

    QString hallwayId() const { return m_hallway.id; }
    const core::Hallway& hallway() const { return m_hallway; }
    void setHallway(const core::Hallway& hallway);

    // Recomputes the corridor between two door points (scene coordinates),
    // given in the order roomA -> roomB.
    void setEnds(const QPointF& doorA, const QPointF& doorB);
    // The centre line of the corridor from roomA's door to roomB's.
    const QPolygonF& path() const { return m_path; }
    qreal length() const { return m_length; }
    // A point `distance` pixels along the path from roomA's door.
    QPointF pointAt(qreal distance) const;

    // Starts a packet at the door of `fromRoomId` (one of the two rooms).
    void sendPacket(const QString& fromRoomId, core::TrafficKind kind);
    int packetCount() const { return static_cast<int>(m_packets.size()); }
    void advance(int ms);

    QRectF boundingRect() const override;
    QPainterPath shape() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;

    static constexpr qreal kWidth = 2.0 * 16; // corridor width: two tiles
    static constexpr qreal kPacketSpeed = 120.0; // pixels per second

signals:
    void clicked(const QString& hallwayId);

protected:
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;

private:
    struct Packet {
        qreal distance = 0; // travelled so far
        bool forward = true; // roomA -> roomB
        core::TrafficKind kind = core::TrafficKind::Message;
    };

    core::Hallway m_hallway;
    QPolygonF m_path;
    qreal m_length = 0;
    QList<Packet> m_packets;
};

} // namespace thunderhead::gui
