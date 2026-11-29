#include "core/model/ExampleWorkspace.h"
#include "core/model/Topology.h"
#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"
#include "gui/world/AgentSprite.h"
#include "gui/world/HallwayItem.h"
#include "gui/world/PixelArt.h"
#include "gui/world/RoomItem.h"
#include "gui/world/ThunderheadSprite.h"
#include "gui/world/WorldScene.h"
#include "gui/WorldView.h"

#include <QSignalSpy>
#include <QTest>

#include <memory>

using namespace thunderhead;
using core::AgentState;
using core::Workspace;
using gui::WorldScene;

namespace {

const QString kScript = QStringLiteral("example-python-script");
const QString kResearch = QStringLiteral("example-research");
const QString kAda = QStringLiteral("example-ada");
const QString kLovelace = QStringLiteral("example-lovelace");

// A scene over the example workspace with the timer and random traffic off,
// so the tests control time.
struct Fixture {
    std::unique_ptr<Workspace> workspace = core::createExampleWorkspace(QStringLiteral("World"));
    core::ActivityMonitor monitor;
    WorldScene scene;

    Fixture()
    {
        scene.setAnimationsRunning(false);
        scene.setAmbientTraffic(false);
        scene.setWorkspace(workspace.get(), &monitor);
    }
    ~Fixture() { scene.setWorkspace(nullptr, nullptr); }

    // Runs the animation clock until nothing is walking (or a time limit).
    void settle(int maxMs = 30000)
    {
        for (int t = 0; t < maxMs; t += 33) {
            scene.advanceAnimations(33);
            bool walking = false;
            for (const core::Agent& a : workspace->agents())
                walking = walking || scene.agentSprite(a.id)->isWalking();
            if (!walking)
                return;
        }
    }

    QRectF roomSceneRect(const QString& roomId) const
    {
        gui::RoomItem* item = scene.roomItem(roomId);
        return item->mapRectToScene(item->roomRect());
    }

    void moveAgent(const QString& agentId, const QString& roomId)
    {
        core::Agent a = *workspace->agent(agentId);
        a.roomId = roomId;
        QVERIFY(workspace->updateAgent(a));
    }
};

} // namespace

class TestWorldView : public QObject {
    Q_OBJECT
private slots:
    // ---------------------------------------------------------------- View

    void zoomIsClamped()
    {
        gui::WorldView view;
        view.setZoomFactor(100.0);
        QCOMPARE(view.zoomFactor(), gui::WorldView::kMaxZoom);
        view.setZoomFactor(0.0);
        QCOMPARE(view.zoomFactor(), gui::WorldView::kMinZoom);
        view.setZoomFactor(3.0);
        QCOMPARE(view.zoomFactor(), 3.0);
        QCOMPARE(view.transform().m11(), 3.0);
    }

    void pixelArtIsNotSmoothed()
    {
        gui::WorldView view;
        QVERIFY(!view.renderHints().testFlag(QPainter::SmoothPixmapTransform));
        QVERIFY(!view.renderHints().testFlag(QPainter::Antialiasing));
    }

    void everyStateHasAnimationFrames()
    {
        const QColor blue(Qt::blue);
        for (AgentState state : core::allAgentStates()) {
            const auto& animation = gui::pixel::agentAnimation(state, blue);
            QVERIFY2(!animation.frames.isEmpty(), qPrintable(core::nameOf(state)));
            QVERIFY(animation.framesPerSecond > 0);
            for (const QPixmap& frame : animation.frames)
                QCOMPARE(frame.size(), QSize(gui::pixel::kSpriteWidth, gui::pixel::kSpriteHeight));
        }
        // Different states look different.
        const QImage idle
            = gui::pixel::agentAnimation(AgentState::Idle, blue).frames.first().toImage();
        const QImage error
            = gui::pixel::agentAnimation(AgentState::Error, blue).frames.first().toImage();
        QVERIFY(idle != error);
    }

    // ---------------------------------------------------------------- Building

    void emptySceneWithoutWorkspace()
    {
        WorldScene scene;
        scene.setAnimationsRunning(false);
        QCOMPARE(scene.roomItemCount(), 0);
        QCOMPARE(scene.agentSpriteCount(), 0);
        QVERIFY(!scene.items().isEmpty()); // the "no workspace" hint
    }

    void buildsOneItemPerEntity()
    {
        Fixture f;
        QCOMPARE(f.scene.roomItemCount(), 3);
        QCOMPARE(f.scene.hallwayItemCount(), 2);
        QCOMPARE(f.scene.agentSpriteCount(), 4);
        QVERIFY(f.scene.roomItem(Workspace::thunderheadRoomId()));
        QCOMPARE(f.scene.roomItem(kScript)->tilePosition(), QPoint(18, 0));
    }

    void agentsStandInsideTheirRooms()
    {
        Fixture f;
        for (const core::Agent& agent : f.workspace->agents()) {
            const QPointF at = f.scene.agentSprite(agent.id)->pos();
            QVERIFY2(f.roomSceneRect(agent.roomId).contains(at), qPrintable(agent.name));
        }
        // And every slot is inside the room.
        gui::RoomItem* room = f.scene.roomItem(kScript);
        for (int i = 0; i < room->slotCount() + 3; ++i)
            QVERIFY(f.roomSceneRect(kScript).contains(room->agentSlot(i)));
    }

    void hubSpotsLeaveRoomForTheThunderhead()
    {
        Fixture f;
        gui::RoomItem* hub = f.scene.roomItem(Workspace::thunderheadRoomId());
        gui::ThunderheadSprite* th = f.scene.thunderheadSprite();
        QVERIFY(th);
        QCOMPARE(th->parentItem(), hub); // moves with its room
        const QRectF cloud = th->mapRectToScene(th->boundingRect());
        for (int i = 0; i < hub->slotCount(); ++i) {
            const QPointF feet = hub->agentSlot(i);
            const QRectF sprite(feet.x() - 8, feet.y() - 24, 16, 24);
            QVERIFY2(!sprite.intersects(cloud), qPrintable(QString::number(i)));
            QVERIFY(f.roomSceneRect(Workspace::thunderheadRoomId()).contains(feet));
        }
        QVERIFY(hub->slotCount() >= 8);
    }

    void thunderheadFollowsItsState()
    {
        Fixture f;
        f.monitor.setState(Workspace::thunderheadRoomId(), AgentState::Thinking);
        QCOMPARE(f.scene.thunderheadSprite()->activityState(), AgentState::Thinking);
        QSignalSpy spy(&f.scene, &WorldScene::thunderheadClicked);
        emit f.scene.thunderheadSprite()->clicked();
        QCOMPARE(spy.size(), 1);
    }

    void hallwaysRunBetweenDoors()
    {
        Fixture f;
        const QString id
            = core::hallwayBetween(*f.workspace, Workspace::thunderheadRoomId(), kScript);
        gui::HallwayItem* hall = f.scene.hallwayItem(id);
        QVERIFY(hall);
        QVERIFY(hall->length() > 0);
        const QRectF hub = f.roomSceneRect(Workspace::thunderheadRoomId());
        const QRectF script = f.roomSceneRect(kScript);
        // Hub at (0,0), script to the east: the corridor leaves the hub's east wall.
        QCOMPARE(hall->path().constFirst().x(), hub.right());
        QCOMPARE(hall->path().constLast().x(), script.left());
    }

    void modelChangesUpdateItems()
    {
        Fixture f;
        core::Room room;
        room.name = QStringLiteral("New");
        room.position = QPoint(-20, 0);
        QVERIFY(f.workspace->addRoom(room));
        QCOMPARE(f.scene.roomItemCount(), 4);
        QVERIFY(!f.workspace->connectRooms(room.id, Workspace::thunderheadRoomId()).isEmpty());
        QCOMPARE(f.scene.hallwayItemCount(), 3);

        core::Room renamed = *f.workspace->room(room.id);
        renamed.name = QStringLiteral("Renamed");
        QVERIFY(f.workspace->updateRoom(renamed));
        QCOMPARE(f.scene.roomItem(room.id)->room().name, QStringLiteral("Renamed"));

        QVERIFY(f.workspace->removeRoom(room.id));
        QCOMPARE(f.scene.roomItemCount(), 3);
        QCOMPARE(f.scene.hallwayItemCount(), 2);

        core::Agent agent;
        agent.name = QStringLiteral("Newbie");
        agent.roleId = QStringLiteral("coder");
        QVERIFY(f.workspace->addAgent(agent));
        QCOMPARE(f.scene.agentSpriteCount(), 5);
        QVERIFY(f.workspace->removeAgent(agent.id));
        QCOMPARE(f.scene.agentSpriteCount(), 4);
    }

    void boardShowsTaskCounts()
    {
        Fixture f;
        auto counts = f.scene.roomItem(kScript)->boardCounts();
        QCOMPARE(counts[static_cast<size_t>(core::TaskStatus::Done)], 1);
        QCOMPARE(counts[static_cast<size_t>(core::TaskStatus::InProgress)], 1);

        core::Task task = *f.workspace->task(QStringLiteral("example-task-write"));
        task.status = core::TaskStatus::Done;
        QVERIFY(f.workspace->updateTask(task));
        counts = f.scene.roomItem(kScript)->boardCounts();
        QCOMPARE(counts[static_cast<size_t>(core::TaskStatus::Done)], 2);
        QCOMPARE(counts[static_cast<size_t>(core::TaskStatus::InProgress)], 0);

        QVERIFY(f.workspace->removeTask(task.id));
        QCOMPARE(
            f.scene.roomItem(kScript)->boardCounts()[static_cast<size_t>(core::TaskStatus::Done)],
            1);
    }

    // ---------------------------------------------------------------- Activity

    void spritesFollowActivityState()
    {
        Fixture f;
        gui::AgentSprite* ada = f.scene.agentSprite(kAda);
        QCOMPARE(ada->activityState(), AgentState::Idle);
        f.monitor.setState(kAda, AgentState::WaitingApproval);
        QCOMPARE(ada->activityState(), AgentState::WaitingApproval);
        QCOMPARE(ada->visualState(), AgentState::WaitingApproval);
        f.monitor.clear();
        QCOMPARE(ada->activityState(), AgentState::Idle);
    }

    void packetsTravelAndExpire()
    {
        Fixture f;
        const QString id
            = core::hallwayBetween(*f.workspace, Workspace::thunderheadRoomId(), kScript);
        gui::HallwayItem* hall = f.scene.hallwayItem(id);
        f.monitor.reportTraffic(id, kScript, core::TrafficKind::Artifact);
        f.monitor.reportTraffic(id, Workspace::thunderheadRoomId(), core::TrafficKind::Message);
        QCOMPARE(hall->packetCount(), 2);

        const int travelMs
            = static_cast<int>(1000 * hall->length() / gui::HallwayItem::kPacketSpeed);
        f.scene.advanceAnimations(travelMs / 2);
        QCOMPARE(hall->packetCount(), 2); // still on the way
        f.scene.advanceAnimations(travelMs);
        QCOMPARE(hall->packetCount(), 0); // arrived and gone
    }

    void closedHallwaysCarryNothing()
    {
        Fixture f;
        core::Hallway h = f.workspace->hallways().first();
        h.open = false;
        QVERIFY(f.workspace->updateHallway(h));
        f.monitor.reportTraffic(h.id, h.roomA, core::TrafficKind::Message);
        QCOMPARE(f.scene.hallwayItem(h.id)->packetCount(), 0);
    }

    void ambientTrafficFlowsOnOpenHallways()
    {
        Fixture f;
        f.scene.setAmbientTraffic(true);
        int seen = 0;
        for (int t = 0; t < 8000; t += 100) {
            f.scene.advanceAnimations(100);
            for (const core::Hallway& h : f.workspace->hallways())
                seen = qMax(seen, f.scene.hallwayItem(h.id)->packetCount());
        }
        QVERIFY(seen > 0);
    }

    // ---------------------------------------------------------------- Movement

    void agentWalksAlongHallways()
    {
        Fixture f;
        gui::AgentSprite* sprite = f.scene.agentSprite(kLovelace);
        QSignalSpy arrived(sprite, &gui::AgentSprite::arrived);

        f.moveAgent(kLovelace, Workspace::thunderheadRoomId()); // research -> script -> hub
        QVERIFY(sprite->isWalking());
        QCOMPARE(sprite->visualState(), AgentState::Walking);
        QCOMPARE(sprite->displayedRoomId(), Workspace::thunderheadRoomId());

        // Part way, it is in a corridor or a room on the route, never elsewhere.
        f.scene.advanceAnimations(1500);
        const QPointF mid = sprite->pos();
        QVERIFY(!f.roomSceneRect(Workspace::thunderheadRoomId()).contains(mid));

        f.settle();
        QVERIFY(!sprite->isWalking());
        QCOMPARE(arrived.size(), 1);
        QVERIFY(f.roomSceneRect(Workspace::thunderheadRoomId()).contains(sprite->pos()));
        QCOMPARE(sprite->visualState(), AgentState::Idle);
    }

    void agentWithoutRouteJumps()
    {
        Fixture f;
        core::Hallway h
            = *f.workspace->hallway(core::hallwayBetween(*f.workspace, kScript, kResearch));
        h.open = false;
        QVERIFY(f.workspace->updateHallway(h));

        f.moveAgent(kLovelace, Workspace::thunderheadRoomId());
        gui::AgentSprite* sprite = f.scene.agentSprite(kLovelace);
        QVERIFY(!sprite->isWalking());
        QVERIFY(f.roomSceneRect(Workspace::thunderheadRoomId()).contains(sprite->pos()));
    }

    void othersCloseTheGapWhenAnAgentLeaves()
    {
        Fixture f;
        f.moveAgent(kAda, kResearch); // Ada was first in the script room
        f.settle();
        // Grace moves up into the first slot.
        QCOMPARE(f.scene.agentSprite(QStringLiteral("example-grace"))->pos(),
            f.scene.roomItem(kScript)->agentSlot(0));
        QVERIFY(f.roomSceneRect(kResearch).contains(f.scene.agentSprite(kAda)->pos()));
    }

    // ---------------------------------------------------------------- Interaction

    void draggingARoomUpdatesTheModel()
    {
        Fixture f;
        gui::RoomItem* room = f.scene.roomItem(kResearch);
        const QString hallId = core::hallwayBetween(*f.workspace, kScript, kResearch);
        const QPointF oldEnd = f.scene.hallwayItem(hallId)->path().constLast();

        room->setPos(QPointF(30 * 16 + 5, 20 * 16 - 3)); // snaps to the grid
        QCOMPARE(room->tilePosition(), QPoint(30, 20));
        QVERIFY(f.scene.hallwayItem(hallId)->path().constLast() != oldEnd); // corridor followed
        QVERIFY(f.roomSceneRect(kResearch).contains(f.scene.agentSprite(kLovelace)->pos()));

        emit room->dragFinished(kResearch, room->tilePosition());
        QCOMPARE(f.workspace->room(kResearch)->position, QPoint(30, 20));
    }

    void selectionFollowsAgents()
    {
        Fixture f;
        QSignalSpy spy(&f.scene, &WorldScene::agentSelected);
        f.scene.selectAgent(kAda);
        QCOMPARE(f.scene.selectedAgentId(), kAda);
        QVERIFY(f.scene.agentSprite(kAda)->isSelectedAgent());
        QCOMPARE(spy.size(), 1);

        f.scene.selectAgent(QStringLiteral("unknown")); // clears
        QVERIFY(f.scene.selectedAgentId().isEmpty());
        QVERIFY(!f.scene.agentSprite(kAda)->isSelectedAgent());

        f.scene.selectAgent(kAda);
        QVERIFY(f.workspace->removeAgent(kAda));
        QVERIFY(f.scene.selectedAgentId().isEmpty());
        QVERIFY(spy.constLast().at(0).toString().isEmpty());
    }

    void clickingAnAgentRequestsInspection()
    {
        Fixture f;
        QSignalSpy spy(&f.scene, &WorldScene::inspectRequested);
        emit f.scene.agentSprite(kAda)->clicked(kAda);
        QCOMPARE(spy.size(), 1);
        QCOMPARE(f.scene.selectedAgentId(), kAda);
    }

    void switchingWorkspacesRebuilds()
    {
        Fixture f;
        auto other = Workspace::createDefault(QStringLiteral("Other"));
        f.scene.setWorkspace(other.get(), &f.monitor);
        QCOMPARE(f.scene.roomItemCount(), 1);
        QCOMPARE(f.scene.agentSpriteCount(), 0);
        // Changes to the old workspace no longer reach the scene.
        core::Room room;
        room.name = QStringLiteral("Ignored");
        QVERIFY(f.workspace->addRoom(room));
        QCOMPARE(f.scene.roomItemCount(), 1);
        f.scene.setWorkspace(nullptr, nullptr);
    }
};

QTEST_MAIN(TestWorldView)
#include "tst_worldview.moc"
