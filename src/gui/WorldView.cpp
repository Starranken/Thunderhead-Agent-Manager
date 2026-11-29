#include "gui/WorldView.h"

#include <QFont>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QPen>
#include <QWheelEvent>

#include <algorithm>

namespace thunderhead::gui {

namespace {

constexpr int kTile = 16; // world units per tile; sprites will be 16x16 or 32x32

const QColor kBackground(0x14, 0x16, 0x1f);
const QColor kFloor(0x2b, 0x2f, 0x45);
const QColor kWall(0x8a, 0x93, 0xc9);
const QColor kLabel(0xe6, 0xe9, 0xff);

} // namespace

WorldView::WorldView(QWidget* parent)
    : QGraphicsView(parent)
    , m_scene(new QGraphicsScene(this))
{
    setObjectName(QStringLiteral("worldView"));
    setScene(m_scene);
    setBackgroundBrush(kBackground);
    setDragMode(QGraphicsView::ScrollHandDrag); // pan by dragging; no scrollbars
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::NoFrame);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    // Pixel art must not be smoothed when scaled.
    setRenderHint(QPainter::Antialiasing, false);
    setRenderHint(QPainter::SmoothPixmapTransform, false);

    buildPlaceholderWorld();
    setZoomFactor(2.0);
}

void WorldView::setZoomFactor(qreal zoom)
{
    m_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    setTransform(QTransform::fromScale(m_zoom, m_zoom));
}

void WorldView::wheelEvent(QWheelEvent* event)
{
    const int steps = event->angleDelta().y() / 120;
    if (steps == 0) {
        QGraphicsView::wheelEvent(event);
        return;
    }
    // Step in halves so the view lands on clean multiples of the tile size.
    setZoomFactor(m_zoom + 0.5 * steps);
    event->accept();
}

void WorldView::buildPlaceholderWorld()
{
    // The Thunderhead's room: 14 x 10 tiles, centred on the origin.
    const QRectF room(-7 * kTile, -5 * kTile, 14 * kTile, 10 * kTile);

    auto* floor = m_scene->addRect(room, QPen(kWall, 4), kFloor);
    floor->setData(0, QStringLiteral("thunderhead-room"));

    auto* label = m_scene->addSimpleText(tr("THUNDERHEAD"));
    QFont font(QStringLiteral("monospace"));
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(10);
    font.setBold(true);
    label->setFont(font);
    label->setBrush(kLabel);
    label->setPos(-label->boundingRect().width() / 2, room.top() + kTile / 2);

    auto* hint = m_scene->addSimpleText(tr("World view placeholder (M2)"));
    font.setBold(false);
    font.setPixelSize(6);
    hint->setFont(font);
    hint->setBrush(kWall);
    hint->setPos(-hint->boundingRect().width() / 2, room.bottom() - kTile);

    m_scene->setSceneRect(room.adjusted(-20 * kTile, -15 * kTile, 20 * kTile, 15 * kTile));
}

} // namespace thunderhead::gui
