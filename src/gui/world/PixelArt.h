#pragma once

#include "core/runtime/ActivityMonitor.h"

#include <QColor>
#include <QFont>
#include <QList>
#include <QPixmap>

namespace thunderhead::gui::pixel {

// World units are pixels at zoom 1. Everything is laid out on a 16 px grid.
constexpr int kTile = 16;

// Agent sprites are 16 x 24: the top 8 rows hold a status bubble or icon,
// the bottom 16 the character. The origin is at the character's feet.
constexpr int kSpriteWidth = 16;
constexpr int kSpriteHeight = 24;

struct Animation {
    QList<QPixmap> frames;
    int framesPerSecond = 4;

    const QPixmap& frameAt(qint64 elapsedMs) const;
};

// Placeholder art, generated in code. Swapping in real sprite sheets later
// only needs another implementation of these two functions.
const Animation& agentAnimation(core::AgentState state, const QColor& bodyColor);

// A stable colour for a role, so every coder looks alike.
QColor roleColor(const QString& roleId);

// Colours shared by the world's items.
namespace palette {
inline const QColor background { 0x14, 0x16, 0x1f };
inline const QColor floorLight { 0x34, 0x39, 0x52 };
inline const QColor floorDark { 0x2d, 0x31, 0x47 };
inline const QColor hubFloorLight { 0x3a, 0x34, 0x58 };
inline const QColor hubFloorDark { 0x32, 0x2d, 0x4d };
inline const QColor wall { 0x8a, 0x93, 0xc9 };
inline const QColor wallShadow { 0x5a, 0x61, 0x8f };
inline const QColor hubWall { 0xc9, 0xa8, 0x5a };
inline const QColor corridor { 0x24, 0x28, 0x3a };
inline const QColor corridorEdge { 0x46, 0x4d, 0x73 };
inline const QColor closedCorridor { 0x3a, 0x22, 0x26 };
inline const QColor label { 0xe6, 0xe9, 0xff };
inline const QColor selection { 0xff, 0xe0, 0x66 };
inline const QColor boardFrame { 0x6b, 0x4a, 0x2f };
inline const QColor boardFace { 0xe9, 0xe4, 0xd3 };
inline const QColor message { 0x5c, 0xe1, 0xe6 };
inline const QColor artifact { 0xff, 0xc8, 0x57 };
inline const QColor agentTransfer { 0xb0, 0x8c, 0xff };
} // namespace palette

QColor trafficColor(core::TrafficKind kind);

// Small, unsmoothed font for labels drawn in world units.
QFont labelFont(int pixelSize = 6, bool bold = false);

} // namespace thunderhead::gui::pixel
