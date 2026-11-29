#include "gui/WorldView.h"

#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QTest>

using thunderhead::gui::WorldView;

class TestWorldView : public QObject {
    Q_OBJECT
private slots:
    void zoomIsClamped()
    {
        WorldView view;
        view.setZoomFactor(100.0);
        QCOMPARE(view.zoomFactor(), WorldView::kMaxZoom);
        view.setZoomFactor(0.0);
        QCOMPARE(view.zoomFactor(), WorldView::kMinZoom);
        view.setZoomFactor(3.0);
        QCOMPARE(view.zoomFactor(), 3.0);
        QCOMPARE(view.transform().m11(), 3.0);
    }

    void placeholderHasThunderheadRoom()
    {
        WorldView view;
        bool found = false;
        for (QGraphicsItem* item : view.worldScene()->items()) {
            if (item->data(0).toString() == QStringLiteral("thunderhead-room"))
                found = true;
        }
        QVERIFY(found);
    }

    void pixelArtIsNotSmoothed()
    {
        WorldView view;
        QVERIFY(!view.renderHints().testFlag(QPainter::SmoothPixmapTransform));
    }
};

QTEST_MAIN(TestWorldView)
#include "tst_worldview.moc"
