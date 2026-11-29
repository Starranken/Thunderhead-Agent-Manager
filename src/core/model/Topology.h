#pragma once

#include <QString>
#include <QStringList>

namespace thunderhead::core {

class Workspace;

// The rooms an agent passes through to get from one room to another, using
// open hallways only, shortest first. Includes both ends; [from] if from == to;
// empty if there is no open route (or either room does not exist).
QStringList roomRoute(
    const Workspace& workspace, const QString& fromRoomId, const QString& toRoomId);

// The id of the hallway connecting two rooms, or an empty string.
QString hallwayBetween(const Workspace& workspace, const QString& roomA, const QString& roomB);

} // namespace thunderhead::core
