#include "core/model/Topology.h"

#include "core/model/Workspace.h"

#include <QHash>
#include <QQueue>
#include <QRect>

#include <algorithm>

namespace thunderhead::core {

QStringList roomRoute(
    const Workspace& workspace, const QString& fromRoomId, const QString& toRoomId)
{
    if (!workspace.room(fromRoomId) || !workspace.room(toRoomId))
        return {};
    if (fromRoomId == toRoomId)
        return { fromRoomId };

    // Breadth-first search over open hallways. Rooms are visited in hallway
    // order, so equal-length routes resolve the same way every time.
    QHash<QString, QString> cameFrom { { fromRoomId, QString() } };
    QQueue<QString> queue;
    queue.enqueue(fromRoomId);
    while (!queue.isEmpty()) {
        const QString current = queue.dequeue();
        if (current == toRoomId)
            break;
        for (const Hallway& h : workspace.hallways()) {
            if (!h.open || !h.touches(current))
                continue;
            const QString next = h.roomA == current ? h.roomB : h.roomA;
            if (cameFrom.contains(next))
                continue;
            cameFrom.insert(next, current);
            queue.enqueue(next);
        }
    }
    if (!cameFrom.contains(toRoomId))
        return {};

    QStringList route;
    for (QString at = toRoomId; !at.isEmpty(); at = cameFrom.value(at))
        route.prepend(at);
    return route;
}

QString hallwayBetween(const Workspace& workspace, const QString& roomA, const QString& roomB)
{
    for (const Hallway& h : workspace.hallways()) {
        if (h.connects(roomA, roomB))
            return h.id;
    }
    return {};
}

QSize roomSizeInTiles(bool thunderheadRoom)
{
    return thunderheadRoom ? QSize(14, 10) : QSize(12, 8);
}

QPoint freeRoomPosition(const Workspace& workspace, const QString& near)
{
    const Room* center = workspace.room(near.isEmpty() ? Workspace::thunderheadRoomId() : near);
    const QPoint origin = center ? center->position : QPoint(0, 0);
    constexpr int kStepX = 18; // room width plus room for a hallway
    constexpr int kStepY = 14;
    constexpr int kGap = 3;

    QList<QRect> taken;
    for (const Room& room : workspace.rooms()) {
        const QSize size = roomSizeInTiles(room.kind == RoomKind::Thunderhead);
        taken << QRect(room.position, size).adjusted(-kGap, -kGap, kGap, kGap);
    }
    const QSize size = roomSizeInTiles(false);
    for (int ring = 1; ring <= 12; ++ring) {
        QList<QPoint> candidates;
        for (int dx = -ring; dx <= ring; ++dx) {
            for (int dy = -ring; dy <= ring; ++dy) {
                if (qMax(qAbs(dx), qAbs(dy)) == ring)
                    candidates << QPoint(origin.x() + dx * kStepX, origin.y() + dy * kStepY);
            }
        }
        // Nearest first; ties broken east, then south, so layouts are stable.
        std::stable_sort(candidates.begin(), candidates.end(), [origin](QPoint a, QPoint b) {
            const int da = (a - origin).manhattanLength();
            const int db = (b - origin).manhattanLength();
            if (da != db)
                return da < db;
            if (a.x() != b.x())
                return a.x() > b.x();
            return a.y() > b.y();
        });
        for (const QPoint& p : std::as_const(candidates)) {
            const QRect rect(p, size);
            const bool free = std::none_of(taken.cbegin(), taken.cend(),
                [&rect](const QRect& r) { return r.intersects(rect); });
            if (free)
                return p;
        }
    }
    return origin + QPoint(kStepX * 13, 0); // far out, but never on top of anything
}

} // namespace thunderhead::core
