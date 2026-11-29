#pragma once

#include "core/model/Entities.h"

#include <QGraphicsObject>

#include <array>

namespace thunderhead::gui {

// A room in the world: tiled floor, walls with doorways where hallways meet
// them, a name plate and, for project rooms, the project board on the back
// wall. Rooms can be dragged; they snap to the tile grid, and the scene writes
// the new position to the model when the drag ends.
class RoomItem : public QGraphicsObject {
    Q_OBJECT
public:
    explicit RoomItem(const core::Room& room, QGraphicsItem* parent = nullptr);

    QString roomId() const { return m_room.id; }
    const core::Room& room() const { return m_room; }
    void setRoom(const core::Room& room);

    // Task counts per status, for the board on the wall.
    void setBoardCounts(const std::array<int, 6>& counts);
    const std::array<int, 6>& boardCounts() const { return m_boardCounts; }

    // Where hallways meet the walls (scene coordinates); drawn as openings.
    void setDoors(const QList<QPointF>& sceneDoors);

    // Size in tiles: the Thunderhead's room is larger.
    QSize sizeInTiles() const;
    QRectF roomRect() const; // in item coordinates, centred on the origin
    QRectF boardRect() const; // in item coordinates; empty for the Thunderhead room
    QPoint tilePosition() const; // current position on the grid

    // Where agent number `index` stands, in scene coordinates. Spots avoid
    // the board and the Thunderhead; past the last spot, agents share spots
    // (slightly offset) rather than spill out of the room.
    QPointF agentSlot(int index) const;
    int slotCount() const { return static_cast<int>(m_slots.size()); }

    // The scene coordinate where this room's hallway to `towards` meets its wall.
    QPointF doorTowards(const QPointF& towards) const;

    QRectF boundingRect() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;

signals:
    void moved(const QString& roomId); // while dragging, every time it snaps to a new tile
    void dragFinished(const QString& roomId, const QPoint& tilePosition);
    void clicked(const QString& roomId);
    void boardClicked(const QString& roomId);

protected:
    QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

private:
    void computeSlots();
    void paintBoard(QPainter* painter) const;
    void paintDoors(QPainter* painter) const;

    core::Room m_room;
    std::array<int, 6> m_boardCounts {};
    QList<QPointF> m_slots; // item coordinates
    QList<QPointF> m_doors; // item coordinates
    QPointF m_pressPos;
};

} // namespace thunderhead::gui
