#include "gui/world/HallwayItem.h"

#include "gui/world/PixelArt.h"

#include <QGraphicsSceneMouseEvent>
#include <QLineF>
#include <QPainter>
#include <QPainterPathStroker>

#include <cmath>

namespace thunderhead::gui {

using namespace pixel;

HallwayItem::HallwayItem(const core::Hallway& hallway, QGraphicsItem* parent)
    : QGraphicsObject(parent)
    , m_hallway(hallway)
{
    setZValue(-1); // under the rooms
}

void HallwayItem::setHallway(const core::Hallway& hallway)
{
    m_hallway = hallway;
    if (!hallway.open)
        m_packets.clear(); // a closed hallway carries nothing
    update();
}

void HallwayItem::setEnds(const QPointF& doorA, const QPointF& doorB)
{
    prepareGeometryChange();
    // Leave each door straight out of its wall, then meet in an L (or a Z
    // when both doors face the same way), so corridors stay on the grid.
    const QPointF delta = doorB - doorA;
    m_path.clear();
    m_path << doorA;
    if (std::abs(delta.x()) >= std::abs(delta.y())) {
        const qreal midX = doorA.x() + delta.x() / 2;
        m_path << QPointF(midX, doorA.y()) << QPointF(midX, doorB.y());
    } else {
        const qreal midY = doorA.y() + delta.y() / 2;
        m_path << QPointF(doorA.x(), midY) << QPointF(doorB.x(), midY);
    }
    m_path << doorB;

    m_length = 0;
    for (qsizetype i = 1; i < m_path.size(); ++i)
        m_length += QLineF(m_path.at(i - 1), m_path.at(i)).length();
    update();
}

QPointF HallwayItem::pointAt(qreal distance) const
{
    if (m_path.isEmpty())
        return {};
    qreal remaining = qBound(0.0, distance, m_length);
    for (qsizetype i = 1; i < m_path.size(); ++i) {
        const QLineF segment(m_path.at(i - 1), m_path.at(i));
        if (remaining <= segment.length())
            return segment.length() > 0 ? segment.pointAt(remaining / segment.length())
                                        : segment.p1();
        remaining -= segment.length();
    }
    return m_path.constLast();
}

void HallwayItem::sendPacket(const QString& fromRoomId, core::TrafficKind kind)
{
    if (!m_hallway.open)
        return;
    Packet packet;
    packet.forward = fromRoomId != m_hallway.roomB;
    packet.kind = kind;
    m_packets.append(packet);
    update();
}

void HallwayItem::advance(int ms)
{
    if (m_packets.isEmpty())
        return;
    const qreal step = kPacketSpeed * ms / 1000.0;
    for (Packet& p : m_packets)
        p.distance += step;
    m_packets.removeIf([this](const Packet& p) { return p.distance >= m_length; });
    update();
}

QRectF HallwayItem::boundingRect() const
{
    const qreal half = kWidth / 2 + 2;
    return m_path.boundingRect().adjusted(-half, -half, half, half);
}

QPainterPath HallwayItem::shape() const
{
    QPainterPath line;
    if (m_path.isEmpty())
        return line;
    line.addPolygon(m_path);
    QPainterPathStroker stroker;
    stroker.setWidth(kWidth);
    stroker.setCapStyle(Qt::SquareCap);
    stroker.setJoinStyle(Qt::MiterJoin);
    return stroker.createStroke(line);
}

void HallwayItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
    if (m_path.size() < 2)
        return;
    painter->setRenderHint(QPainter::Antialiasing, false);

    // Edge, then floor: two square-capped strokes give clean pixel corners.
    auto stroke = [&](qreal width, const QColor& color) {
        QPen pen(color, width, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin);
        painter->setPen(pen);
        painter->drawPolyline(m_path);
    };
    stroke(kWidth, palette::corridorEdge);
    stroke(kWidth - 6, m_hallway.open ? palette::corridor : palette::closedCorridor);

    if (!m_hallway.open) {
        // A barrier sign in the middle: no traffic passes.
        const QPointF mid = pointAt(m_length / 2);
        painter->fillRect(
            QRectF(mid.x() - 6, mid.y() - 6, 12, 12), palette::closedCorridor.lighter(160));
        painter->fillRect(QRectF(mid.x() - 4, mid.y() - 1, 8, 2), palette::label);
        return;
    }

    // A dashed data line down the middle, so even quiet hallways read as networks.
    QPen dash(palette::corridorEdge, 2, Qt::CustomDashLine, Qt::FlatCap, Qt::MiterJoin);
    dash.setDashPattern({ 2, 4 });
    painter->setPen(dash);
    painter->drawPolyline(m_path);

    // Packets: a bright 4x4 square with a short trail.
    for (const Packet& p : std::as_const(m_packets)) {
        const qreal d = p.forward ? p.distance : m_length - p.distance;
        const qreal back = p.forward ? -5 : 5;
        const QColor color = trafficColor(p.kind);
        QColor trail = color;
        trail.setAlpha(110);
        const QPointF tail = pointAt(d + back);
        painter->fillRect(QRectF(tail.x() - 1.5, tail.y() - 1.5, 3, 3), trail);
        const QPointF head = pointAt(d);
        painter->fillRect(QRectF(std::round(head.x()) - 2, std::round(head.y()) - 2, 4, 4), color);
    }
}

void HallwayItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    event->accept(); // needed to receive the release
}

void HallwayItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    if (event->button() == Qt::LeftButton)
        emit clicked(m_hallway.id);
}

} // namespace thunderhead::gui
