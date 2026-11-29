#include "core/model/ExampleWorkspace.h"
#include "core/model/Topology.h"
#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"
#include "gui/MainWindow.h"
#include "gui/panels/AgentInspector.h"
#include "gui/panels/DebugPanel.h"
#include "gui/panels/ProjectBoardWidget.h"
#include "gui/world/AgentSprite.h"
#include "gui/world/HallwayItem.h"
#include "gui/world/RoomItem.h"
#include "gui/world/WorldScene.h"
#include "gui/WorldView.h"

#include <QCoreApplication>
#include <QDockWidget>
#include <QLabel>
#include <QPlainTextEdit>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace thunderhead;
using core::AgentState;
using core::TaskStatus;
using core::Workspace;

namespace {

const QString kScript = QStringLiteral("example-python-script");
const QString kResearch = QStringLiteral("example-research");
const QString kAda = QStringLiteral("example-ada");

QString labelText(QWidget* parent, const char* name)
{
    auto* label = parent->findChild<QLabel*>(QString::fromLatin1(name));
    return label ? label->text() : QStringLiteral("<missing %1>").arg(QLatin1String(name));
}

} // namespace

class TestPanels : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(m_settingsDir.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("ThunderheadTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_panels"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    }

    // ---------------------------------------------------------------- Inspector

    void inspectorShowsAgentDetails()
    {
        auto ws = core::createExampleWorkspace(QStringLiteral("Panels"));
        core::ActivityMonitor monitor;
        gui::AgentInspector inspector;
        inspector.setSources(ws.get(), &monitor);
        auto* stack = inspector.findChild<QStackedWidget*>();
        QCOMPARE(stack->currentIndex(), 0); // nothing selected

        inspector.showAgent(kAda);
        QCOMPARE(stack->currentIndex(), 1);
        QCOMPARE(labelText(&inspector, "inspector.name"), QStringLiteral("Ada"));
        QCOMPARE(labelText(&inspector, "inspector.role"), QStringLiteral("Coder"));
        QVERIFY(labelText(&inspector, "inspector.provider")
                    .contains(QStringLiteral("qwen2.5-coder:14b")));
        QCOMPARE(labelText(&inspector, "inspector.room"), QStringLiteral("Python Script"));
        QVERIFY(
            labelText(&inspector, "inspector.tasks").contains(QStringLiteral("Write the script")));
        QVERIFY(labelText(&inspector, "inspector.permissions").contains(QStringLiteral("status")));
        QCOMPARE(labelText(&inspector, "inspector.state"), QStringLiteral("Idle"));
        inspector.setSources(nullptr, nullptr);
    }

    void inspectorUpdatesLive()
    {
        auto ws = core::createExampleWorkspace(QStringLiteral("Panels"));
        core::ActivityMonitor monitor;
        monitor.appendOutput(kAda, QStringLiteral("earlier line"));
        gui::AgentInspector inspector;
        inspector.setSources(ws.get(), &monitor);
        inspector.showAgent(kAda);
        auto* output = inspector.findChild<QPlainTextEdit*>(QStringLiteral("inspector.output"));
        QCOMPARE(output->toPlainText(), QStringLiteral("earlier line")); // history is shown

        monitor.setState(kAda, AgentState::Working, QStringLiteral("Running pytest"));
        QVERIFY(
            labelText(&inspector, "inspector.state").contains(QStringLiteral("Running pytest")));
        monitor.appendOutput(kAda, QStringLiteral("3 passed"));
        monitor.appendOutput(QStringLiteral("example-grace"), QStringLiteral("not Ada's"));
        QCOMPARE(output->toPlainText(), QStringLiteral("earlier line\n3 passed"));

        core::Agent moved = *ws->agent(kAda);
        moved.roomId = kResearch;
        QVERIFY(ws->updateAgent(moved));
        QCOMPARE(labelText(&inspector, "inspector.room"), QStringLiteral("Research"));

        QVERIFY(ws->removeAgent(kAda));
        QVERIFY(inspector.agentId().isEmpty());
        QCOMPARE(inspector.findChild<QStackedWidget*>()->currentIndex(), 0);
        inspector.setSources(nullptr, nullptr);
    }

    // ---------------------------------------------------------------- Board

    void boardShowsColumnsAndFollowsChanges()
    {
        auto ws = core::createExampleWorkspace(QStringLiteral("Panels"));
        gui::ProjectBoardWidget board;
        board.setWorkspace(ws.get());
        QCOMPARE(board.roomId(), kScript); // first project room
        QCOMPARE(board.cardCount(TaskStatus::Backlog), 1);
        QCOMPARE(board.cardCount(TaskStatus::Todo), 1);
        QCOMPARE(board.cardCount(TaskStatus::InProgress), 1);
        QCOMPARE(board.cardCount(TaskStatus::Done), 1);

        core::Task task = *ws->task(QStringLiteral("example-task-write"));
        task.status = TaskStatus::Review;
        QVERIFY(ws->updateTask(task));
        QCOMPARE(board.cardCount(TaskStatus::InProgress), 0);
        QCOMPARE(board.cardCount(TaskStatus::Review), 1);

        board.showRoom(kResearch);
        QCOMPARE(board.roomId(), kResearch);
        QCOMPARE(board.cardCount(TaskStatus::Backlog), 0);

        board.showRoom(Workspace::thunderheadRoomId()); // not a project: ignored
        QCOMPARE(board.roomId(), kResearch);

        QVERIFY(ws->removeRoom(kResearch)); // falls back to another project room
        QCOMPARE(board.roomId(), kScript);
        board.setWorkspace(nullptr);
    }

    // ---------------------------------------------------------------- Debug panel

    void debugPanelDrivesEverything()
    {
        auto ws = core::createExampleWorkspace(QStringLiteral("Panels"));
        core::ActivityMonitor monitor;
        gui::WorldScene scene;
        scene.setAnimationsRunning(false);
        scene.setAmbientTraffic(false);
        scene.setWorkspace(ws.get(), &monitor);
        gui::DebugPanel panel;
        panel.setSources(ws.get(), &monitor, &scene);

        // Every state button's action reaches the monitor and the sprite.
        const QList<AgentState>& states = core::allAgentStates();
        for (int i = 0; i < states.size(); ++i) {
            panel.setState(kAda, i);
            QCOMPARE(monitor.activity(kAda).state, states.at(i));
            QCOMPARE(scene.agentSprite(kAda)->activityState(), states.at(i));
        }
        panel.setState(Workspace::thunderheadRoomId(), 2);
        QCOMPARE(monitor.activity(Workspace::thunderheadRoomId()).state, states.at(2));

        panel.moveAgent(kAda, kResearch);
        QCOMPARE(ws->agent(kAda)->roomId, kResearch);
        QVERIFY(scene.agentSprite(kAda)->isWalking());

        const QString hallway = core::hallwayBetween(*ws, Workspace::thunderheadRoomId(), kScript);
        panel.sendPacket(hallway, true, 1);
        QCOMPARE(scene.hallwayItem(hallway)->packetCount(), 1);

        panel.appendOutput(kAda, QStringLiteral("hello"));
        QCOMPARE(monitor.activity(kAda).recentOutput.constLast(), QStringLiteral("hello"));

        const QString added = panel.addAgent(QStringLiteral("tester"));
        QVERIFY(ws->agent(added));
        QCOMPARE(scene.agentSpriteCount(), 5);

        // Demo mode only ever does valid things.
        for (int i = 0; i < 300; ++i)
            panel.demoStep();
        QVERIFY(ws->validate().isEmpty());
        panel.setDemoRunning(true);
        QVERIFY(panel.isDemoRunning());
        panel.setDemoRunning(false);

        panel.setSources(nullptr, nullptr, nullptr);
        scene.setWorkspace(nullptr, nullptr);
    }

    // ---------------------------------------------------------------- Main window

    void mainWindowWiresWorldToPanels()
    {
        QTemporaryDir dir;
        gui::MainWindow window;
        QVERIFY(window.createWorkspace(QStringLiteral("Wired"), dir.path(), true, nullptr));
        gui::WorldScene* scene = window.worldView()->worldScene();
        QCOMPARE(scene->agentSpriteCount(), 4);

        // Clicking an agent shows it in the inspector.
        emit scene->agentSprite(kAda)->clicked(kAda);
        QCOMPARE(window.agentInspector()->agentId(), kAda);

        // Clicking a room's board shows that board.
        emit scene->boardRequested(kResearch);
        QCOMPARE(window.projectBoard()->roomId(), kResearch);
        QVERIFY(!window.findChild<QDockWidget*>(QString::fromLatin1(gui::MainWindow::kBoardDock))
                     ->isHidden());

        // Dragging a room is a change to save.
        emit scene->roomItem(kResearch)->dragFinished(kResearch, QPoint(40, 40));
        QVERIFY(window.isWorkspaceModified());
        QVERIFY(window.saveWorkspace(nullptr));

        // The debug dock exists but starts hidden.
        auto* debug
            = window.findChild<QDockWidget*>(QString::fromLatin1(gui::MainWindow::kDebugDock));
        QVERIFY(debug);
        QVERIFY(debug->isHidden());
    }

    void switchingWorkspacesResetsPanels()
    {
        QTemporaryDir a, b;
        gui::MainWindow window;
        QVERIFY(window.createWorkspace(QStringLiteral("A"), a.path(), true, nullptr));
        window.activityMonitor()->setState(kAda, AgentState::Error);
        emit window.worldView()->worldScene()->agentSprite(kAda)->clicked(kAda);

        QVERIFY(window.createWorkspace(QStringLiteral("B"), b.path(), false, nullptr));
        QCOMPARE(window.worldView()->worldScene()->agentSpriteCount(), 0);
        QVERIFY(window.agentInspector()->agentId().isEmpty());
        QCOMPARE(window.activityMonitor()->activity(kAda).state, AgentState::Idle);
        QVERIFY(window.projectBoard()->roomId().isEmpty());
    }

private:
    QTemporaryDir m_settingsDir;
};

QTEST_MAIN(TestPanels)
#include "tst_panels.moc"
