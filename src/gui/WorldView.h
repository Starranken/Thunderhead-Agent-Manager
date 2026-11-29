#pragma once

#include <QGraphicsView>

class QGraphicsScene;

namespace thunderhead::gui {

// The pixel-art world: rooms, hallways and agents. In M0 it only draws the
// Thunderhead's room as a placeholder; M2 replaces the contents with real items.
class WorldView : public QGraphicsView {
    Q_OBJECT
public:
    explicit WorldView(QWidget* parent = nullptr);

    QGraphicsScene* worldScene() const { return m_scene; }

    // Zoom is clamped and stepped so pixel art stays crisp.
    qreal zoomFactor() const { return m_zoom; }
    void setZoomFactor(qreal zoom);

    static constexpr qreal kMinZoom = 0.5;
    static constexpr qreal kMaxZoom = 6.0;

protected:
    void wheelEvent(QWheelEvent* event) override;

private:
    void buildPlaceholderWorld();

    QGraphicsScene* m_scene = nullptr;
    qreal m_zoom = 1.0;
};

} // namespace thunderhead::gui
