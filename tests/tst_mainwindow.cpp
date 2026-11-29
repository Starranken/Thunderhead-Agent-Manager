#include "gui/MainWindow.h"
#include "gui/WorldView.h"

#include <QDockWidget>
#include <QMenu>
#include <QTest>

using thunderhead::gui::MainWindow;

class TestMainWindow : public QObject {
    Q_OBJECT
private slots:
    void centralWidgetIsWorldView()
    {
        MainWindow window;
        QVERIFY(window.worldView() != nullptr);
        QCOMPARE(window.centralWidget(), window.worldView());
    }

    void allPanelDocksExist_data()
    {
        QTest::addColumn<QString>("objectName");
        QTest::newRow("chat") << QString::fromLatin1(MainWindow::kChatDock);
        QTest::newRow("inspector") << QString::fromLatin1(MainWindow::kInspectorDock);
        QTest::newRow("board") << QString::fromLatin1(MainWindow::kBoardDock);
        QTest::newRow("approvals") << QString::fromLatin1(MainWindow::kApprovalsDock);
        QTest::newRow("spending") << QString::fromLatin1(MainWindow::kSpendingDock);
    }

    void allPanelDocksExist()
    {
        QFETCH(QString, objectName);
        MainWindow window;
        auto* dock = window.findChild<QDockWidget*>(objectName);
        QVERIFY2(dock, qPrintable(objectName));
        QVERIFY(dock->widget() != nullptr);
    }

    void viewMenuTogglesEveryDock()
    {
        MainWindow window;
        auto* viewMenu = window.findChild<QMenu*>(QStringLiteral("menu.view"));
        QVERIFY(viewMenu);
        const auto docks = window.findChildren<QDockWidget*>();
        QCOMPARE(viewMenu->actions().size(), docks.size());
        for (QDockWidget* dock : docks)
            QVERIFY(viewMenu->actions().contains(dock->toggleViewAction()));
    }

    void windowShowsAndCloses()
    {
        MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(window.isVisible());
    }
};

QTEST_MAIN(TestMainWindow)
#include "tst_mainwindow.moc"
