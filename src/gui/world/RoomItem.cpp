#include "gui/world/RoomItem.h"

#include "gui/world/HallwayItem.h"
#include "gui/world/PixelArt.h"

#include <QCursor>
#include <QGraphicsSceneMouseEvent>
#include <QPainter>

#include <cmath>

namespace thunderhead::gui {

using namespace pixel;

namespace {

constexpr int kWall = 4; // wall thickness in pixels (the back wall is twice this)
constexpr qreal kSlotSpacing = 2.5 * kTile;

// Board column colours, in TaskStatus order.
const std::array<QColor, 6> kStatusColors = {
    QColor(0x9a, 0x9a, 0xa8), // backlog
    QColor(0x6f, 0xa8, 0xff), // to do
    QColor(0xff, 0xc8, 0x57), // in progress
    QColor(0xb0, 0x8c, 0xff), // review
    QColor(0x66, 0xd1, 0x7a), // done
    QColor(0xe8, 0x4a, 0x4a), // blocked
};

} // namespace

RoomItem::RoomItem(const core::Room& room, QGraphicsItem* parent)
    : QGraphicsObject(parent)
{
    setFlag(ItemIsMovable);
    setFlag(ItemSendsGeometryChanges);
    setCursor(Qt::OpenHandCursor);
    setZValue(0);
    m_room = room;
    computeSlots();
    setRoom(room);
}

void RoomItem::setRoom(const core::Room& room)
{
    const bool resized = room.kind != m_room.kind;
    if (resized)
        prepareGeometryChange();
    m_room = room;
    if (resized)
        computeSlots();
    setToolTip(
        room.description.isEmpty() ? room.name : room.name + QLatin1Char('\n') + room.description);
    setPos(room.position * kTile);
    update();
}

void RoomItem::setBoardCounts(const std::array<int, 6>& counts)
{
    if (counts == m_boardCounts)
        return;
    m_boardCounts = counts;
    update(boardRect());
}

void RoomItem::setDoors(const QList<QPointF>& sceneDoors)
{
    m_doors.clear();
    for (const QPointF& p : sceneDoors)
        m_doors << mapFromScene(p);
    update();
}

QSize RoomItem::sizeInTiles() const
{
    return m_room.kind == core::RoomKind::Thunderhead ? QSize(14, 10) : QSize(12, 8);
}

QRectF RoomItem::roomRect() const
{
    const QSizeF size = QSizeF(sizeInTiles()) * kTile;
    return QRectF(QPointF(-size.width() / 2, -size.height() / 2), size);
}

QRectF RoomItem::boardRect() const
{
    if (m_room.kind != core::RoomKind::Project)
        return {};
    const QRectF r = roomRect();
    return QRectF(r.right() - 5.5 * kTile, r.top() + kWall + 2, 4.5 * kTile, 2 * kTile);
}

QPoint RoomItem::tilePosition() const
{
    return QPoint(qRound(pos().x() / kTile), qRound(pos().y() / kTile));
}

void RoomItem::computeSlots()
{
    // A grid of spots on the floor (positions are where an agent's feet are;
    // the sprite reaches 24 px above). Spots that would overlap the board or
    // the Thunderhead in the middle of its room are left out.
    m_slots.clear();
    const QRectF r = roomRect();
    const bool hub = m_room.kind == core::RoomKind::Thunderhead;
    const qreal top = r.top() + (hub ? 3.0 : 4.5) * kTile;
    const QRectF keepClear
        = hub ? QRectF(-3.5 * kTile, -3 * kTile, 7 * kTile, 5.5 * kTile) : QRectF();

    for (qreal y = top; y <= r.bottom() - kTile; y += kSlotSpacing) {
        for (qreal x = r.left() + 1.75 * kTile; x <= r.right() - 1.75 * kTile; x += kSlotSpacing) {
            if (!keepClear.contains(QPointF(x, y)))
                m_slots << QPointF(x, y);
        }
    }
    Q_ASSERT(!m_slots.isEmpty());
}

QPointF RoomItem::agentSlot(int index) const
{
    const int count = static_cast<int>(m_slots.size());
    const int overflow = index / count;
    const QPointF spot = m_slots.at(index % count) + QPointF(overflow * 3, overflow * 2);
    return mapToScene(spot);
}

QPointF RoomItem::doorTowards(const QPointF& towards) const
{
    // Hallways leave from the middle of the wall that faces the other room.
    const QPointF local = mapFromScene(towards);
    const QRectF r = roomRect();
    QPointF door;
    if (std::abs(local.x()) * r.height() >= std::abs(local.y()) * r.width())
        door = QPointF(local.x() > 0 ? r.right() : r.left(), 0);
    else
        door = QPointF(0, local.y() > 0 ? r.bottom() : r.top());
    return mapToScene(door);
}

QRectF RoomItem::boundingRect() const
{
    // Room plus the name plate above it.
    return roomRect().adjusted(-2, -kTile, 2, 2);
}

void RoomItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
    const bool hub = m_room.kind == core::RoomKind::Thunderhead;
    const QRectF r = roomRect();
    painter->setRenderHint(QPainter::Antialiasing, false);

    // Checkerboard floor.
    const QColor light = hub ? palette::hubFloorLight : palette::floorLight;
    const QColor dark = hub ? palette::hubFloorDark : palette::floorDark;
    const QSize tiles = sizeInTiles();
    for (int ty = 0; ty < tiles.height(); ++ty) {
        for (int tx = 0; tx < tiles.width(); ++tx) {
            painter->fillRect(QRectF(r.left() + tx * kTile, r.top() + ty * kTile, kTile, kTile),
                (tx + ty) % 2 ? dark : light);
        }
    }

    // Walls: a thicker back wall gives a little depth.
    const QColor wall = hub ? palette::hubWall : palette::wall;
    painter->fillRect(QRectF(r.left(), r.top(), r.width(), kWall * 2), wall);
    painter->fillRect(QRectF(r.left(), r.top() + kWall * 2, r.width(), 2), palette::wallShadow);
    painter->fillRect(QRectF(r.left(), r.bottom() - kWall, r.width(), kWall), wall);
    painter->fillRect(QRectF(r.left(), r.top(), kWall, r.height()), wall);
    painter->fillRect(QRectF(r.right() - kWall, r.top(), kWall, r.height()), wall);
    paintDoors(painter);

    if (hub) {
        // A carpet ring under the Thunderhead's console.
        const QRectF ring(-3 * kTile, -2.5 * kTile, 6 * kTile, 4.5 * kTile);
        painter->fillRect(ring, palette::hubWall.darker(220));
        painter->fillRect(ring.adjusted(4, 4, -4, -4), palette::hubFloorDark.darker(115));
    } else {
        paintBoard(painter);
    }

    // Name plate, centred above the room.
    painter->setFont(labelFont(8, true));
    const QRectF plate(r.left(), r.top() - kTile, r.width(), kTile - 2);
    painter->setPen(hub ? palette::hubWall : palette::label);
    painter->drawText(plate, Qt::AlignHCenter | Qt::AlignBottom, m_room.name);
}

void RoomItem::paintDoors(QPainter* painter) const
{
    // An opening the width of the corridor floor, through the wall.
    const QRectF r = roomRect();
    const qreal half = (HallwayItem::kWidth - 6) / 2;
    const qreal depth = kWall * 2 + 2; // deep enough for the back wall
    auto near = [](qreal a, qreal b) { return std::abs(a - b) < 0.5; };
    for (const QPointF& d : m_doors) {
        QRectF opening;
        if (near(d.x(), r.left()))
            opening = QRectF(r.left(), d.y() - half, kWall, 2 * half);
        else if (near(d.x(), r.right()))
            opening = QRectF(r.right() - kWall, d.y() - half, kWall, 2 * half);
        else if (near(d.y(), r.top()))
            opening = QRectF(d.x() - half, r.top(), 2 * half, depth);
        else if (near(d.y(), r.bottom()))
            opening = QRectF(d.x() - half, r.bottom() - kWall, 2 * half, kWall);
        if (!opening.isNull())
            painter->fillRect(opening, palette::corridor);
    }
}

void RoomItem::paintBoard(QPainter* painter) const
{
    const QRectF b = boardRect();
    painter->fillRect(b, palette::boardFrame);
    const QRectF face = b.adjusted(2, 2, -2, -2);
    painter->fillRect(face, palette::boardFace);

    // Six columns; each task is a small sticky note (up to 4 shown per column).
    const qreal columnWidth = face.width() / 6.0;
    for (int col = 0; col < 6; ++col) {
        const qreal x = face.left() + col * columnWidth;
        if (col > 0)
            painter->fillRect(QRectF(x, face.top() + 1, 1, face.height() - 2), palette::boardFrame);
        const int shown = qMin(m_boardCounts[static_cast<size_t>(col)], 4);
        for (int i = 0; i < shown; ++i) {
            painter->fillRect(QRectF(x + 2, face.top() + 2 + i * 6, columnWidth - 4, 4),
                kStatusColors[static_cast<size_t>(col)]);
        }
    }
}

QVariant RoomItem::itemChange(GraphicsItemChange change, const QVariant& value)
{
    if (change == ItemPositionChange) {
        // Snap to the tile grid while dragging.
        const QPointF p = value.toPointF();
        return QPointF(std::round(p.x() / kTile) * kTile, std::round(p.y() / kTile) * kTile);
    }
    if (change == ItemPositionHasChanged)
        emit moved(m_room.id);
    return QGraphicsObject::itemChange(change, value);
}

void RoomItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    m_pressPos = pos();
    setCursor(Qt::ClosedHandCursor);
    QGraphicsObject::mousePressEvent(event);
}

void RoomItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    setCursor(Qt::OpenHandCursor);
    QGraphicsObject::mouseReleaseEvent(event);
    if (pos() != m_pressPos) {
        emit dragFinished(m_room.id, tilePosition());
    } else if (event->button() == Qt::LeftButton) {
        if (boardRect().contains(event->pos()))
            emit boardClicked(m_room.id);
        else
            emit clicked(m_room.id);
    }
}

} // namespace thunderhead::gui
