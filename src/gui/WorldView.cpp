#include "gui/WorldView.h"

#include "gui/world/RoomItem.h"
#include "gui/world/WorldScene.h"

#include <QPainter>
#include <QWheelEvent>

#include <algorithm>

namespace thunderhead::gui {

WorldView::WorldView(QWidget* parent)
    : QGraphicsView(parent)
    , m_scene(new WorldScene(this))
{
    setObjectName(QStringLiteral("worldView"));
    setScene(m_scene);
    setDragMode(QGraphicsView::ScrollHandDrag); // pan by dragging; no scrollbars
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::NoFrame);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setViewportUpdateMode(QGraphicsView::BoundingRectViewportUpdate);
    // Pixel art must not be smoothed when scaled.
    setRenderHint(QPainter::Antialiasing, false);
    setRenderHint(QPainter::SmoothPixmapTransform, false);

    setZoomFactor(2.0);
}

void WorldView::setZoomFactor(qreal zoom)
{
    m_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    setTransform(QTransform::fromScale(m_zoom, m_zoom));
}

void WorldView::centerOnWorld()
{
    if (RoomItem* hub = m_scene->roomItem(core::Workspace::thunderheadRoomId()))
        centerOn(hub);
    else
        centerOn(0, 0);
}

void WorldView::setPausedOverlay(bool paused)
{
    if (paused == m_paused)
        return;
    m_paused = paused;
    // Scrolling copies pixels; repaint everything so the banner stays put.
    setViewportUpdateMode(
        paused ? QGraphicsView::FullViewportUpdate : QGraphicsView::BoundingRectViewportUpdate);
    viewport()->update();
}

void WorldView::drawForeground(QPainter* painter, const QRectF& rect)
{
    QGraphicsView::drawForeground(painter, rect);
    if (!m_paused)
        return;
    // Drawn in viewport pixels, not world units, so it stays put while panning.
    painter->save();
    painter->resetTransform();
    const QRect band(0, 0, viewport()->width(), 28);
    painter->fillRect(band, QColor(0xc0, 0x39, 0x2b, 220));
    painter->setPen(Qt::white);
    QFont font = painter->font();
    font.setBold(true);
    painter->setFont(font);
    painter->drawText(
        band, Qt::AlignCenter, tr("All agents are paused. Press Resume Agents to continue."));
    painter->restore();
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

} // namespace thunderhead::gui
