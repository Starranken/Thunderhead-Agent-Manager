#include "core/model/Workspace.h"
#include "core/persistence/WorkspaceStore.h"
#include "gui/MainWindow.h"
#include "gui/WorldView.h"

#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QLabel>
#include <QMenu>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using thunderhead::core::Task;
using thunderhead::core::Workspace;
using thunderhead::core::WorkspaceStore;
using thunderhead::gui::MainWindow;

class TestMainWindow : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        // Keep settings and app data away from the real user profile.
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(m_settingsDir.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("ThunderheadTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_mainwindow"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    }

    void init() { QSettings().clear(); }

    void cleanupTestCase()
    {
        // openStartupWorkspace() may have created the default workspace in the test app data.
        QDir(WorkspaceStore::workspacesRoot()).removeRecursively();
    }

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

    void windowShows()
    {
        MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(window.isVisible());
    }

    void saveIsDisabledWithoutWorkspace()
    {
        MainWindow window;
        QVERIFY(!window.workspace());
        auto* save = window.findChild<QAction*>(QStringLiteral("action.saveWorkspace"));
        QVERIFY(save);
        QVERIFY(!save->isEnabled());
        QString error;
        QVERIFY(!window.saveWorkspace(&error));
        QVERIFY(!error.isEmpty());
    }

    void createWorkspaceSavesAndBecomesCurrent()
    {
        QTemporaryDir dir;
        MainWindow window;
        QString error;
        QVERIFY2(window.createWorkspace(QStringLiteral("Alpha"), dir.path(), true, &error),
            qPrintable(error));
        QVERIFY(window.workspace());
        QCOMPARE(window.workspace()->name(), QStringLiteral("Alpha"));
        QVERIFY(WorkspaceStore::isWorkspaceDir(dir.path()));
        QVERIFY(!window.isWorkspaceModified());
        QVERIFY(window.windowTitle().startsWith(QStringLiteral("Alpha")));
        QVERIFY(window.findChild<QAction*>(QStringLiteral("action.saveWorkspace"))->isEnabled());

        // Creating a second workspace in the same folder is refused.
        QVERIFY(!window.createWorkspace(QStringLiteral("Beta"), dir.path(), false, &error));
        QCOMPARE(window.workspace()->name(), QStringLiteral("Alpha"));
    }

    void changesMarkModifiedAndSaveClears()
    {
        QTemporaryDir dir;
        MainWindow window;
        QVERIFY(window.createWorkspace(QStringLiteral("Edits"), dir.path(), true, nullptr));

        Task task;
        task.roomId = QStringLiteral("example-python-script");
        task.title = QStringLiteral("Package it");
        QVERIFY(window.workspace()->addTask(task));
        QVERIFY(window.isWorkspaceModified());
        QVERIFY(window.isWindowModified());

        const auto* summary = window.findChild<QLabel*>(QStringLiteral("workspaceSummary"));
        QVERIFY(summary);
        QVERIFY2(summary->text().contains(QStringLiteral("5 tasks")), qPrintable(summary->text()));

        QString error;
        QVERIFY2(window.saveWorkspace(&error), qPrintable(error));
        QVERIFY(!window.isWorkspaceModified());
    }

    // M1's definition of done: a workspace with rooms, agents and tasks
    // survives save -> restart -> load.
    void workspaceSurvivesRestart()
    {
        QTemporaryDir dir;
        QString taskId;
        {
            MainWindow first;
            QVERIFY(first.createWorkspace(QStringLiteral("Persistent"), dir.path(), true, nullptr));
            Task task;
            task.roomId = QStringLiteral("example-python-script");
            task.title = QStringLiteral("Survive a restart");
            QVERIFY(first.workspace()->addTask(task));
            taskId = task.id;
            QVERIFY(first.saveWorkspace(nullptr));
        } // the first window (the "first run") is gone

        MainWindow second;
        second.openStartupWorkspace(); // reopens the last workspace from settings
        QVERIFY(second.workspace());
        QCOMPARE(QDir(second.workspaceDir()), QDir(dir.path()));
        QCOMPARE(second.workspace()->name(), QStringLiteral("Persistent"));
        QCOMPARE(second.workspace()->rooms().size(), 3);
        QCOMPARE(second.workspace()->agents().size(), 4);
        QCOMPARE(second.workspace()->tasks().size(), 5);
        QVERIFY(second.workspace()->task(taskId));
        QVERIFY(!second.isWorkspaceModified());
    }

    void startupCreatesDefaultWorkspaceOnFirstRun()
    {
        MainWindow window;
        window.openStartupWorkspace();
        QVERIFY(window.workspace());
        QCOMPARE(window.workspace()->name(), QStringLiteral("My Workspace"));
        QVERIFY(WorkspaceStore::isWorkspaceDir(window.workspaceDir()));
        QCOMPARE(window.workspace()->rooms().size(), 1); // just the Thunderhead room
    }

    void openReportsBadFolder()
    {
        QTemporaryDir dir;
        MainWindow window;
        QString error;
        QVERIFY(!window.openWorkspace(dir.path(), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!window.workspace());
    }

private:
    QTemporaryDir m_settingsDir;
};

QTEST_MAIN(TestMainWindow)
#include "tst_mainwindow.moc"
