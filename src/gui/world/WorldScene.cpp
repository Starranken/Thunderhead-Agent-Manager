#include "gui/world/WorldScene.h"

#include "core/model/Topology.h"
#include "gui/world/AgentSprite.h"
#include "gui/world/HallwayItem.h"
#include "gui/world/PixelArt.h"
#include "gui/world/RoomItem.h"
#include "gui/world/ThunderheadSprite.h"

#include <QFileDialog>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSimpleTextItem>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QRandomGenerator>

#include <cmath>

namespace thunderhead::gui {

using core::Workspace;
using EntityKind = core::Workspace::EntityKind;
using namespace pixel;

namespace {

constexpr int kFrameMs = 33; // ~30 frames per second
constexpr int kAmbientMinMs = 900;
constexpr int kAmbientMaxMs = 3200;

int randomAmbientDelay()
{
    return QRandomGenerator::global()->bounded(kAmbientMinMs, kAmbientMaxMs);
}

} // namespace

WorldScene::WorldScene(QObject* parent)
    : QGraphicsScene(parent)
{
    setBackgroundBrush(palette::background);
    setItemIndexMethod(QGraphicsScene::NoIndex); // items move every frame

    m_timer.setInterval(kFrameMs);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        const qint64 elapsed = m_clock.restart();
        // After a stall (debugger, sleep) don't jump agents across the map.
        advanceAnimations(static_cast<int>(qMin<qint64>(elapsed, 200)));
    });
    setAnimationsRunning(true);
    rebuild();
}

WorldScene::~WorldScene()
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
}

QPoint WorldScene::tileAt(const QPointF& scenePos)
{
    return QPoint(qRound(scenePos.x() / kTile), qRound(scenePos.y() / kTile));
}

void WorldScene::setWorkspace(core::Workspace* workspace, core::ActivityMonitor* monitor)
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();

    m_workspace = workspace;
    m_monitor = monitor;

    if (m_workspace) {
        m_connections
            << connect(m_workspace, &Workspace::entityAdded, this, &WorldScene::onEntityAdded)
            << connect(m_workspace, &Workspace::entityChanged, this, &WorldScene::onEntityChanged)
            << connect(m_workspace, &Workspace::entityRemoved, this, &WorldScene::onEntityRemoved);
    }
    if (m_monitor) {
        m_connections << connect(m_monitor, &core::ActivityMonitor::stateChanged, this,
            [this](const QString& agentId, core::AgentState state, const QString&) {
                if (AgentSprite* sprite = m_agents.value(agentId))
                    sprite->setActivityState(state);
                else if (agentId == Workspace::thunderheadRoomId() && m_thunderhead)
                    m_thunderhead->setActivityState(state);
            });
        m_connections << connect(m_monitor, &core::ActivityMonitor::trafficReported, this,
            [this](const QString& hallwayId, const QString& fromRoomId, core::TrafficKind kind) {
                if (HallwayItem* item = m_hallways.value(hallwayId))
                    item->sendPacket(fromRoomId, kind);
            });
        m_connections << connect(m_monitor, &core::ActivityMonitor::cleared, this, [this] {
            for (AgentSprite* sprite : std::as_const(m_agents))
                sprite->setActivityState(core::AgentState::Idle);
            if (m_thunderhead)
                m_thunderhead->setActivityState(core::AgentState::Idle);
        });
    }
    rebuild();
}

// ------------------------------------------------------------------ Building

void WorldScene::clearItems()
{
    m_rooms.clear();
    m_hallways.clear();
    m_agents.clear();
    m_thunderhead = nullptr;
    m_ambientCountdownMs.clear();
    m_emptyHint = nullptr;
    clear(); // deletes every item
    if (!m_selectedAgentId.isEmpty()) {
        m_selectedAgentId.clear();
        emit agentSelected(QString());
    }
}

void WorldScene::rebuild()
{
    clearItems();
    if (!m_workspace) {
        m_emptyHint = addSimpleText(tr("No workspace open. Use File → New or Open."));
        m_emptyHint->setFont(labelFont(8));
        m_emptyHint->setBrush(palette::label);
        m_emptyHint->setPos(-m_emptyHint->boundingRect().width() / 2, 0);
        setSceneRect(-400, -300, 800, 600);
        return;
    }

    for (const core::Room& room : m_workspace->rooms())
        addRoomItem(room);
    for (const core::Hallway& hallway : m_workspace->hallways())
        addHallwayItem(hallway);
    for (const core::Agent& agent : m_workspace->agents())
        addAgentSprite(agent);
    for (const core::Room& room : m_workspace->rooms()) {
        updateBoardCounts(room.id);
        layoutRoom(room.id, true);
    }
    if (m_monitor) {
        for (AgentSprite* sprite : std::as_const(m_agents))
            sprite->setActivityState(m_monitor->activity(sprite->agentId()).state);
        if (m_thunderhead)
            m_thunderhead->setActivityState(
                m_monitor->activity(Workspace::thunderheadRoomId()).state);
    }
    // Leave plenty of room to pan and to place new rooms.
    setSceneRect(itemsBoundingRect().adjusted(-60 * kTile, -40 * kTile, 60 * kTile, 40 * kTile));
}

void WorldScene::addRoomItem(const core::Room& room)
{
    auto* item = new RoomItem(room);
    addItem(item);
    m_rooms.insert(room.id, item);
    connect(item, &RoomItem::moved, this, &WorldScene::onRoomMoved);
    connect(item, &RoomItem::dragFinished, this, &WorldScene::onRoomDragFinished);
    connect(item, &RoomItem::clicked, this, [this](const QString& id) {
        selectAgent(QString());
        emit roomSelected(id);
    });
    connect(item, &RoomItem::boardClicked, this, &WorldScene::boardRequested);

    if (room.kind == core::RoomKind::Thunderhead) {
        // The Thunderhead lives in its room and moves with it.
        m_thunderhead = new ThunderheadSprite(item);
        connect(m_thunderhead, &ThunderheadSprite::clicked, this, &WorldScene::thunderheadClicked);
    }
}

void WorldScene::addHallwayItem(const core::Hallway& hallway)
{
    auto* item = new HallwayItem(hallway);
    addItem(item);
    m_hallways.insert(hallway.id, item);
    m_ambientCountdownMs.insert(hallway.id, randomAmbientDelay());
    updateHallwayGeometry(item);
}

void WorldScene::addAgentSprite(const core::Agent& agent)
{
    auto* sprite = new AgentSprite(agent);
    addItem(sprite);
    m_agents.insert(agent.id, sprite);
    connect(sprite, &AgentSprite::clicked, this, [this](const QString& id) {
        selectAgent(id);
        emit inspectRequested(id);
    });
    sprite->placeAt(slotFor(agent));
}

// ------------------------------------------------------------------ Model changes

void WorldScene::onEntityAdded(EntityKind kind, const QString& id)
{
    switch (kind) {
    case EntityKind::Room:
        if (const core::Room* room = m_workspace->room(id))
            addRoomItem(*room);
        break;
    case EntityKind::Hallway:
        if (const core::Hallway* hallway = m_workspace->hallway(id))
            addHallwayItem(*hallway);
        break;
    case EntityKind::Agent:
        if (const core::Agent* agent = m_workspace->agent(id)) {
            addAgentSprite(*agent);
            layoutRoom(agent->roomId, true);
        }
        break;
    case EntityKind::Task:
        if (const core::Task* task = m_workspace->task(id))
            updateBoardCounts(task->roomId);
        break;
    case EntityKind::Role:
        break;
    }
}

void WorldScene::onEntityChanged(EntityKind kind, const QString& id)
{
    switch (kind) {
    case EntityKind::Room:
        if (RoomItem* item = m_rooms.value(id); item && m_workspace->room(id)) {
            item->setRoom(*m_workspace->room(id)); // moves it if the position changed
            onRoomMoved(id);
        }
        break;
    case EntityKind::Hallway:
        if (HallwayItem* item = m_hallways.value(id); item && m_workspace->hallway(id))
            item->setHallway(*m_workspace->hallway(id));
        break;
    case EntityKind::Agent: {
        AgentSprite* sprite = m_agents.value(id);
        const core::Agent* agent = m_workspace->agent(id);
        if (!sprite || !agent)
            break;
        const QString oldRoom = sprite->displayedRoomId();
        sprite->setAgent(*agent);
        if (agent->roomId != oldRoom) {
            routeAgent(sprite);
            layoutRoom(oldRoom, false); // the others close the gap
        }
        layoutRoom(agent->roomId, false);
        break;
    }
    case EntityKind::Task:
        // The task may have moved status (counts) — rooms never change for a task.
        if (const core::Task* task = m_workspace->task(id))
            updateBoardCounts(task->roomId);
        break;
    case EntityKind::Role:
        for (AgentSprite* sprite : std::as_const(m_agents))
            sprite->update(); // colours are per role
        break;
    }
}

void WorldScene::onEntityRemoved(EntityKind kind, const QString& id)
{
    switch (kind) {
    case EntityKind::Room:
        delete m_rooms.take(id);
        break;
    case EntityKind::Hallway:
        if (HallwayItem* item = m_hallways.take(id)) {
            const core::Hallway gone = item->hallway();
            delete item;
            refreshDoors(gone.roomA);
            refreshDoors(gone.roomB);
        }
        m_ambientCountdownMs.remove(id);
        break;
    case EntityKind::Agent: {
        AgentSprite* sprite = m_agents.take(id);
        if (!sprite)
            break;
        const QString room = sprite->displayedRoomId();
        delete sprite;
        if (m_selectedAgentId == id)
            selectAgent(QString());
        layoutRoom(room, false);
        break;
    }
    case EntityKind::Task:
        // The task is gone, so its room is unknown here: refresh every board.
        for (const QString& roomId : m_rooms.keys())
            updateBoardCounts(roomId);
        break;
    case EntityKind::Role:
        break;
    }
}

// ------------------------------------------------------------------ Rooms

void WorldScene::onRoomMoved(const QString& roomId)
{
    for (HallwayItem* item : std::as_const(m_hallways)) {
        if (item->hallway().touches(roomId))
            updateHallwayGeometry(item);
    }
    layoutRoom(roomId, true);
}

void WorldScene::onRoomDragFinished(const QString& roomId, const QPoint& tilePosition)
{
    if (!m_workspace)
        return;
    const core::Room* room = m_workspace->room(roomId);
    if (!room || room->position == tilePosition)
        return;
    core::Room moved = *room;
    moved.position = tilePosition;
    m_workspace->updateRoom(moved); // marks the workspace modified
}

void WorldScene::updateHallwayGeometry(HallwayItem* item)
{
    RoomItem* a = m_rooms.value(item->hallway().roomA);
    RoomItem* b = m_rooms.value(item->hallway().roomB);
    if (!a || !b)
        return;
    item->setEnds(a->doorTowards(b->pos()), b->doorTowards(a->pos()));
    refreshDoors(a->roomId());
    refreshDoors(b->roomId());
}

void WorldScene::refreshDoors(const QString& roomId)
{
    RoomItem* room = m_rooms.value(roomId);
    if (!room)
        return;
    QList<QPointF> doors;
    for (HallwayItem* item : std::as_const(m_hallways)) {
        if (item->path().isEmpty())
            continue;
        if (item->hallway().roomA == roomId)
            doors << item->path().constFirst();
        else if (item->hallway().roomB == roomId)
            doors << item->path().constLast();
    }
    room->setDoors(doors);
}

void WorldScene::updateBoardCounts(const QString& roomId)
{
    RoomItem* item = m_rooms.value(roomId);
    if (!item || !m_workspace)
        return;
    std::array<int, 6> counts {};
    for (const core::Task& task : m_workspace->tasksInRoom(roomId))
        ++counts[static_cast<size_t>(task.status)];
    item->setBoardCounts(counts);
}

// ------------------------------------------------------------------ Agents

QPointF WorldScene::slotFor(const core::Agent& agent) const
{
    RoomItem* room = m_rooms.value(agent.roomId);
    if (!room)
        return {};
    const QList<core::Agent> inRoom = m_workspace->agentsInRoom(agent.roomId);
    for (int i = 0; i < inRoom.size(); ++i) {
        if (inRoom.at(i).id == agent.id)
            return room->agentSlot(i);
    }
    return room->agentSlot(0);
}

void WorldScene::layoutRoom(const QString& roomId, bool instant)
{
    if (!m_workspace || !m_rooms.contains(roomId))
        return;
    for (const core::Agent& agent : m_workspace->agentsInRoom(roomId)) {
        AgentSprite* sprite = m_agents.value(agent.id);
        if (!sprite)
            continue;
        const QPointF slot = slotFor(agent);
        if (sprite->isWalking()) {
            // Still on the way: keep the route, aim for the new slot at the end.
            sprite->setFinalWaypoint(slot);
        } else if (instant) {
            sprite->placeAt(slot);
        } else if (sprite->pos() != slot) {
            sprite->walkTo({ slot });
        }
    }
}

void WorldScene::routeAgent(AgentSprite* sprite)
{
    const core::Agent& agent = sprite->agent();
    const QString from = sprite->displayedRoomId();
    const QString to = agent.roomId;
    const QPointF finalSlot = slotFor(agent);
    sprite->setDisplayedRoomId(to);

    const QStringList route = core::roomRoute(*m_workspace, from, to);
    if (route.size() < 2) {
        // Same room, or no open hallway route: no walk to show.
        if (from == to)
            sprite->walkTo({ finalSlot });
        else
            sprite->placeAt(finalSlot);
        return;
    }

    QList<QPointF> waypoints;
    for (qsizetype i = 1; i < route.size(); ++i) {
        HallwayItem* hall
            = m_hallways.value(core::hallwayBetween(*m_workspace, route.at(i - 1), route.at(i)));
        if (!hall)
            continue;
        QPolygonF path = hall->path();
        if (hall->hallway().roomA != route.at(i - 1))
            std::reverse(path.begin(), path.end());
        for (const QPointF& p : std::as_const(path))
            waypoints << p;
    }
    waypoints << finalSlot;
    sprite->walkTo(waypoints);
}

void WorldScene::selectAgent(const QString& agentId)
{
    if (agentId == m_selectedAgentId)
        return;
    if (AgentSprite* old = m_agents.value(m_selectedAgentId))
        old->setSelected(false);
    m_selectedAgentId = m_agents.contains(agentId) ? agentId : QString();
    if (AgentSprite* sprite = m_agents.value(m_selectedAgentId))
        sprite->setSelected(true);
    emit agentSelected(m_selectedAgentId);
}

// ------------------------------------------------------------------ Animation

void WorldScene::setAnimationsRunning(bool running)
{
    if (running) {
        m_clock.start();
        m_timer.start();
    } else {
        m_timer.stop();
    }
}

void WorldScene::setAmbientTraffic(bool enabled)
{
    m_ambientTraffic = enabled;
}

void WorldScene::advanceAnimations(int ms)
{
    if (ms <= 0)
        return;
    if (m_ambientTraffic)
        spawnAmbientPackets(ms);
    for (HallwayItem* item : std::as_const(m_hallways))
        item->advance(ms);
    for (AgentSprite* sprite : std::as_const(m_agents))
        sprite->advance(ms);
    if (m_thunderhead)
        m_thunderhead->advance(ms);
}

void WorldScene::spawnAmbientPackets(int ms)
{
    for (auto it = m_ambientCountdownMs.begin(); it != m_ambientCountdownMs.end(); ++it) {
        it.value() -= ms;
        if (it.value() > 0)
            continue;
        it.value() = randomAmbientDelay();
        HallwayItem* item = m_hallways.value(it.key());
        if (!item || !item->hallway().open)
            continue;
        const bool fromA = QRandomGenerator::global()->bounded(2) == 0;
        item->sendPacket(
            fromA ? item->hallway().roomA : item->hallway().roomB, core::TrafficKind::Message);
    }
}

// ------------------------------------------------------------------ Mouse

void WorldScene::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    QGraphicsScene::mousePressEvent(event);
    // A click on empty space clears the agent selection.
    if (event->button() == Qt::LeftButton && !itemAt(event->scenePos(), QTransform()))
        selectAgent(QString());
}

void WorldScene::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
    if (!m_workspace)
        return;
    // Topmost item first: agents, then rooms, then hallways.
    for (QGraphicsItem* item : items(event->scenePos())) {
        if (auto* agent = dynamic_cast<AgentSprite*>(item))
            return showAgentMenu(agent, event);
        if (auto* room = dynamic_cast<RoomItem*>(item))
            return showRoomMenu(room, event);
        if (auto* hallway = dynamic_cast<HallwayItem*>(item))
            return showHallwayMenu(hallway, event);
    }
    showEmptySpaceMenu(event);
}

void WorldScene::reportError(QWidget* parent, const QString& error) const
{
    if (!error.isEmpty())
        QMessageBox::warning(parent, tr("Thunderhead"), error);
}

void WorldScene::showEmptySpaceMenu(QGraphicsSceneContextMenuEvent* event)
{
    QWidget* parent = event->widget();
    const QPoint tile = tileAt(event->scenePos());
    QMenu menu(parent);
    menu.addAction(tr("New Project Room Here..."), [this, parent, tile] {
        bool ok = false;
        const QString name = QInputDialog::getText(
            parent, tr("New Project Room"), tr("Project name:"), QLineEdit::Normal, QString(), &ok)
                                 .trimmed();
        if (!ok || name.isEmpty())
            return;
        core::Room room;
        room.name = name;
        room.position = tile;
        QString error;
        if (!m_workspace->addRoom(room, &error))
            return reportError(parent, error);
        // New teams report to the Thunderhead: connect them to its room.
        m_workspace->connectRooms(Workspace::thunderheadRoomId(), room.id);
    });
    menu.exec(event->screenPos());
}

void WorldScene::showRoomMenu(RoomItem* item, QGraphicsSceneContextMenuEvent* event)
{
    QWidget* parent = event->widget();
    const QString roomId = item->roomId();
    const bool isProject = item->room().kind == core::RoomKind::Project;
    QMenu menu(parent);

    menu.addAction(tr("Rename..."), [this, parent, roomId] {
        const core::Room* room = m_workspace->room(roomId);
        if (!room)
            return;
        bool ok = false;
        const QString name = QInputDialog::getText(
            parent, tr("Rename Room"), tr("Name:"), QLineEdit::Normal, room->name, &ok)
                                 .trimmed();
        if (!ok || name.isEmpty() || name == room->name)
            return;
        core::Room renamed = *room;
        renamed.name = name;
        QString error;
        if (!m_workspace->updateRoom(renamed, &error))
            reportError(parent, error);
    });

    if (isProject) {
        menu.addAction(tr("Edit Goal..."), [this, parent, roomId] {
            const core::Room* room = m_workspace->room(roomId);
            if (!room)
                return;
            bool ok = false;
            const QString goal = QInputDialog::getMultiLineText(parent, tr("Project Goal"),
                tr("What should this project achieve?"), room->description, &ok);
            if (!ok || goal == room->description)
                return;
            core::Room edited = *room;
            edited.description = goal.trimmed();
            QString error;
            if (!m_workspace->updateRoom(edited, &error))
                reportError(parent, error);
        });
        menu.addAction(tr("Set Project Folder..."), [this, parent, roomId] {
            const core::Room* room = m_workspace->room(roomId);
            if (!room)
                return;
            const QString dir = QFileDialog::getExistingDirectory(
                parent, tr("Project Folder for %1").arg(room->name), room->location.path);
            if (dir.isEmpty())
                return;
            core::Room changed = *m_workspace->room(roomId);
            changed.location = { core::LocationKind::Local, dir };
            QString error;
            if (!m_workspace->updateRoom(changed, &error))
                reportError(parent, error);
        });
        menu.addAction(tr("Open Board"), [this, roomId] { emit boardRequested(roomId); });
    }

    menu.addAction(tr("New Agent Here..."), [this, roomId] { emit newAgentRequested(roomId); });

    // Connect to any room not already connected.
    QMenu* connectMenu = menu.addMenu(tr("Connect To"));
    for (const core::Room& other : m_workspace->rooms()) {
        if (other.id == roomId || !core::hallwayBetween(*m_workspace, roomId, other.id).isEmpty())
            continue;
        const QString otherId = other.id;
        connectMenu->addAction(other.name, [this, parent, roomId, otherId] {
            QString error;
            if (m_workspace->connectRooms(roomId, otherId, &error).isEmpty())
                reportError(parent, error);
        });
    }
    connectMenu->setEnabled(!connectMenu->isEmpty());

    if (isProject) {
        menu.addSeparator();
        menu.addAction(tr("Delete Room..."), [this, parent, roomId] {
            const core::Room* room = m_workspace->room(roomId);
            if (!room)
                return;
            const int tasks = static_cast<int>(m_workspace->tasksInRoom(roomId).size());
            const auto answer = QMessageBox::question(parent, tr("Delete Room"),
                tr("Delete \"%1\"? Its %n task(s) and hallways are removed, and its agents "
                   "return to the Thunderhead's room.",
                    nullptr, tasks)
                    .arg(room->name));
            if (answer != QMessageBox::Yes)
                return;
            QString error;
            if (!m_workspace->removeRoom(roomId, &error))
                reportError(parent, error);
        });
    }
    menu.exec(event->screenPos());
}

void WorldScene::showHallwayMenu(HallwayItem* item, QGraphicsSceneContextMenuEvent* event)
{
    QWidget* parent = event->widget();
    const QString hallwayId = item->hallwayId();
    const bool open = item->hallway().open;
    QMenu menu(parent);
    menu.addAction(
        open ? tr("Close Hallway") : tr("Open Hallway"), [this, parent, hallwayId, open] {
            const core::Hallway* hallway = m_workspace->hallway(hallwayId);
            if (!hallway)
                return;
            core::Hallway changed = *hallway;
            changed.open = !open;
            QString error;
            if (!m_workspace->updateHallway(changed, &error))
                reportError(parent, error);
        });
    menu.addAction(tr("Delete Hallway"), [this, parent, hallwayId] {
        QString error;
        if (!m_workspace->removeHallway(hallwayId, &error))
            reportError(parent, error);
    });
    menu.exec(event->screenPos());
}

void WorldScene::showAgentMenu(AgentSprite* sprite, QGraphicsSceneContextMenuEvent* event)
{
    QWidget* parent = event->widget();
    const QString agentId = sprite->agentId();
    QMenu menu(parent);
    if (m_runtime && m_runtime->isRunning(agentId)) {
        menu.addAction(tr("Stop Working"), [this, agentId] {
            if (m_runtime)
                m_runtime->stopAgent(agentId);
        });
        menu.addSeparator();
    }
    menu.addAction(tr("Edit Agent..."), [this, agentId] { emit editAgentRequested(agentId); });
    menu.addAction(tr("Inspect"), [this, agentId] {
        selectAgent(agentId);
        emit inspectRequested(agentId);
    });
    QMenu* moveMenu = menu.addMenu(tr("Move To"));
    for (const core::Room& room : m_workspace->rooms()) {
        if (room.id == sprite->agent().roomId)
            continue;
        const QString roomId = room.id;
        moveMenu->addAction(room.name, [this, parent, agentId, roomId] {
            const core::Agent* agent = m_workspace->agent(agentId);
            if (!agent)
                return;
            core::Agent moved = *agent;
            moved.roomId = roomId;
            QString error;
            if (!m_workspace->updateAgent(moved, &error))
                reportError(parent, error);
        });
    }
    menu.exec(event->screenPos());
}

} // namespace thunderhead::gui
