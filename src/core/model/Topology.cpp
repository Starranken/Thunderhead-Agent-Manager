#include "core/model/Topology.h"

#include "core/model/Workspace.h"

#include <QHash>
#include <QQueue>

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

} // namespace thunderhead::core
