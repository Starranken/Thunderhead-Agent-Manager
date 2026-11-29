#pragma once

#include <QGraphicsView>

namespace thunderhead::gui {

class WorldScene;

// The window onto the pixel-art world. Pan by dragging empty space, zoom
// with the mouse wheel (in steps, so pixels stay crisp), drag rooms to move
// them, right-click for editing menus.
class WorldView : public QGraphicsView {
    Q_OBJECT
public:
    explicit WorldView(QWidget* parent = nullptr);

    WorldScene* worldScene() const { return m_scene; }

    qreal zoomFactor() const { return m_zoom; }
    void setZoomFactor(qreal zoom);

    // Centres the view on the Thunderhead's room (or the middle of the world).
    void centerOnWorld();

    static constexpr qreal kMinZoom = 0.5;
    static constexpr qreal kMaxZoom = 6.0;

protected:
    void wheelEvent(QWheelEvent* event) override;

private:
    WorldScene* m_scene = nullptr;
    qreal m_zoom = 1.0;
};

} // namespace thunderhead::gui
