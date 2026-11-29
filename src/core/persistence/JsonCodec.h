#pragma once

// JSON form of each entity. Writers always produce every field; readers accept
// missing optional fields (using the defaults from Entities.h) but reject
// missing required fields, wrong types and unknown enum names, so a damaged
// file is reported rather than half-loaded.

#include "core/model/Entities.h"

#include <QJsonObject>
#include <QStringList>

namespace thunderhead::core::json {

QJsonObject toJson(const Room& room);
QJsonObject toJson(const Hallway& hallway);
QJsonObject toJson(const Role& role);
QJsonObject toJson(const Agent& agent);
// Tasks are stored on their room's board, so the room id is not written.
QJsonObject toJson(const Task& task);

// Each reader returns false and appends messages to *errors on failure.
// `where` names the location in the file for those messages, e.g. "rooms[2]".
bool fromJson(const QJsonObject& obj, const QString& where, Room* out, QStringList* errors);
bool fromJson(const QJsonObject& obj, const QString& where, Hallway* out, QStringList* errors);
bool fromJson(const QJsonObject& obj, const QString& where, Role* out, QStringList* errors);
bool fromJson(const QJsonObject& obj, const QString& where, Agent* out, QStringList* errors);
bool fromJson(const QJsonObject& obj, const QString& where, Task* out, QStringList* errors);

} // namespace thunderhead::core::json
