#pragma once

#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/runtime/RuntimeManager.h"

#include <QElapsedTimer>
#include <QGraphicsScene>
#include <QHash>
#include <QPointer>
#include <QTimer>

namespace thunderhead::gui {

class AgentSprite;
class HallwayItem;
class RoomItem;
class ThunderheadSprite;

// The world as a scene: one item per room, hallway and agent, kept in step
// with the workspace (model) and the activity monitor (runtime state).
//
// Changes flow one way: the model and the monitor emit signals, the scene
// updates its items. The scene changes the model only for direct user
// actions: dragging a room, and the right-click menus.
class WorldScene : public QGraphicsScene {
    Q_OBJECT
public:
    explicit WorldScene(QObject* parent = nullptr);
    ~WorldScene() override;

    // Either may be null. The scene does not own them.
    void setWorkspace(core::Workspace* workspace, core::ActivityMonitor* monitor);
    // Enables "Stop Working" on agents. May be null.
    void setRuntime(core::RuntimeManager* runtime) { m_runtime = runtime; }
    core::Workspace* workspace() const { return m_workspace; }

    RoomItem* roomItem(const QString& roomId) const { return m_rooms.value(roomId); }
    HallwayItem* hallwayItem(const QString& hallwayId) const { return m_hallways.value(hallwayId); }
    AgentSprite* agentSprite(const QString& agentId) const { return m_agents.value(agentId); }
    int roomItemCount() const { return static_cast<int>(m_rooms.size()); }
    int hallwayItemCount() const { return static_cast<int>(m_hallways.size()); }
    int agentSpriteCount() const { return static_cast<int>(m_agents.size()); }
    ThunderheadSprite* thunderheadSprite() const { return m_thunderhead; }

    QString selectedAgentId() const { return m_selectedAgentId; }
    void selectAgent(const QString& agentId);

    // Animation clock. It runs on a timer by default; tests stop the timer
    // and advance time by hand.
    void setAnimationsRunning(bool running);
    void advanceAnimations(int ms);

    // Gentle random packets on open hallways, so the network looks alive.
    void setAmbientTraffic(bool enabled);
    bool ambientTraffic() const { return m_ambientTraffic; }

    // Where a room centred on `scenePos` would sit on the tile grid.
    static QPoint tileAt(const QPointF& scenePos);

signals:
    void agentSelected(const QString& agentId); // empty when the selection is cleared
    void roomSelected(const QString& roomId);
    void boardRequested(const QString& roomId);
    void inspectRequested(const QString& agentId);
    void thunderheadClicked();
    void editAgentRequested(const QString& agentId);
    void newAgentRequested(const QString& roomId);

protected:
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;

private:
    void rebuild();
    void clearItems();

    void addRoomItem(const core::Room& room);
    void addHallwayItem(const core::Hallway& hallway);
    void addAgentSprite(const core::Agent& agent);

    void onEntityAdded(core::Workspace::EntityKind kind, const QString& id);
    void onEntityChanged(core::Workspace::EntityKind kind, const QString& id);
    void onEntityRemoved(core::Workspace::EntityKind kind, const QString& id);

    void onRoomMoved(const QString& roomId);
    void onRoomDragFinished(const QString& roomId, const QPoint& tilePosition);

    void updateHallwayGeometry(HallwayItem* item);
    void refreshDoors(const QString& roomId);
    void updateBoardCounts(const QString& roomId);
    // Gives every agent in the room its slot; `instant` skips walking.
    void layoutRoom(const QString& roomId, bool instant);
    // Sends an agent along the hallways from the room it is shown in to its model room.
    void routeAgent(AgentSprite* sprite);
    QPointF slotFor(const core::Agent& agent) const;

    void spawnAmbientPackets(int ms);

    // Right-click menus.
    void showEmptySpaceMenu(QGraphicsSceneContextMenuEvent* event);
    void showRoomMenu(RoomItem* room, QGraphicsSceneContextMenuEvent* event);
    void showHallwayMenu(HallwayItem* hallway, QGraphicsSceneContextMenuEvent* event);
    void showAgentMenu(AgentSprite* agent, QGraphicsSceneContextMenuEvent* event);
    void reportError(QWidget* parent, const QString& error) const;

    QPointer<core::Workspace> m_workspace;
    QPointer<core::ActivityMonitor> m_monitor;
    QPointer<core::RuntimeManager> m_runtime;
    QList<QMetaObject::Connection> m_connections;

    QHash<QString, RoomItem*> m_rooms;
    QHash<QString, HallwayItem*> m_hallways;
    QHash<QString, AgentSprite*> m_agents;
    ThunderheadSprite* m_thunderhead = nullptr; // child of the Thunderhead room's item
    QGraphicsSimpleTextItem* m_emptyHint = nullptr;

    QString m_selectedAgentId;

    QTimer m_timer;
    QElapsedTimer m_clock;
    bool m_ambientTraffic = true;
    QHash<QString, int> m_ambientCountdownMs; // per hallway
};

} // namespace thunderhead::gui
