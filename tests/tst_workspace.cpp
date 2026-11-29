#include "core/model/ExampleWorkspace.h"
#include "core/model/Workspace.h"

#include <QSignalSpy>
#include <QTest>

using namespace thunderhead::core;

namespace {

Room projectRoom(const QString& name)
{
    Room r;
    r.name = name;
    return r;
}

// Adds a project room and returns its id.
QString addProject(Workspace& ws, const QString& name)
{
    Room r = projectRoom(name);
    if (!ws.addRoom(r))
        return {};
    return r.id;
}

QString addAgent(Workspace& ws, const QString& name, const QString& roomId = {})
{
    Agent a;
    a.name = name;
    a.roleId = QStringLiteral("coder");
    a.roomId = roomId;
    if (!ws.addAgent(a))
        return {};
    return a.id;
}

QString addTask(
    Workspace& ws, const QString& roomId, const QString& title, const QString& assignee = {})
{
    Task t;
    t.roomId = roomId;
    t.title = title;
    t.assigneeId = assignee;
    if (!ws.addTask(t))
        return {};
    return t.id;
}

} // namespace

class TestWorkspace : public QObject {
    Q_OBJECT
private slots:
    void newWorkspaceHasOnlyTheThunderheadRoom()
    {
        Workspace ws(QStringLiteral("Test"));
        QCOMPARE(ws.rooms().size(), 1);
        QCOMPARE(ws.thunderheadRoom().id, Workspace::thunderheadRoomId());
        QCOMPARE(ws.thunderheadRoom().kind, RoomKind::Thunderhead);
        QVERIFY(ws.validate().isEmpty());
    }

    void defaultWorkspaceHasStandardRoles()
    {
        auto ws = Workspace::createDefault(QStringLiteral("Test"));
        for (const char* id : { "coder", "tester", "reviewer", "researcher" })
            QVERIFY2(ws->role(QString::fromLatin1(id)), id);
    }

    void addRoomAssignsIdAndEmits()
    {
        Workspace ws(QStringLiteral("Test"));
        QSignalSpy added(&ws, &Workspace::entityAdded);
        QSignalSpy changed(&ws, &Workspace::changed);

        Room r = projectRoom(QStringLiteral("Script"));
        QVERIFY(ws.addRoom(r));
        QVERIFY(isValidId(r.id));
        QVERIFY(ws.room(r.id));
        QCOMPARE(added.size(), 1);
        QCOMPARE(added.at(0).at(0).value<Workspace::EntityKind>(), Workspace::EntityKind::Room);
        QCOMPARE(added.at(0).at(1).toString(), r.id);
        QCOMPARE(changed.size(), 1);
    }

    void rejectsInvalidRooms()
    {
        Workspace ws(QStringLiteral("Test"));
        QSignalSpy changed(&ws, &Workspace::changed);
        QString error;

        Room unnamed;
        QVERIFY(!ws.addRoom(unnamed, &error));
        QVERIFY(!error.isEmpty());

        Room secondHub = projectRoom(QStringLiteral("Hub 2"));
        secondHub.kind = RoomKind::Thunderhead;
        QVERIFY(!ws.addRoom(secondHub, &error));

        Room traversal = projectRoom(QStringLiteral("Evil"));
        traversal.id = QStringLiteral("../outside");
        QVERIFY(!ws.addRoom(traversal, &error));

        Room duplicate = projectRoom(QStringLiteral("Dup"));
        duplicate.id = Workspace::thunderheadRoomId();
        QVERIFY(!ws.addRoom(duplicate, &error));

        QCOMPARE(ws.rooms().size(), 1);
        QCOMPARE(changed.size(), 0); // refused changes emit nothing
    }

    void thunderheadRoomCannotBeRemovedOrDemoted()
    {
        Workspace ws(QStringLiteral("Test"));
        QVERIFY(!ws.removeRoom(Workspace::thunderheadRoomId()));

        Room hub = ws.thunderheadRoom();
        hub.kind = RoomKind::Project;
        QVERIFY(!ws.updateRoom(hub));

        hub = ws.thunderheadRoom();
        hub.name = QStringLiteral("The Hub");
        QVERIFY(ws.updateRoom(hub)); // renaming is fine
        QCOMPARE(ws.thunderheadRoom().name, QStringLiteral("The Hub"));
    }

    void hallwayRules()
    {
        auto ws = Workspace::createDefault(QStringLiteral("Test"));
        const QString hub = Workspace::thunderheadRoomId();
        const QString a = addProject(*ws, QStringLiteral("A"));
        const QString b = addProject(*ws, QStringLiteral("B"));

        QVERIFY(!ws->connectRooms(hub, a).isEmpty());
        QVERIFY(!ws->connectRooms(a, b).isEmpty()); // a room may branch off another room
        QVERIFY(ws->connectRooms(a, hub).isEmpty()); // already connected (either direction)
        QVERIFY(ws->connectRooms(a, a).isEmpty()); // no self-hallways
        QVERIFY(ws->connectRooms(a, QStringLiteral("missing")).isEmpty());
        QCOMPARE(ws->hallways().size(), 2);
        QCOMPARE(ws->hallwaysOf(a).size(), 2);
    }

    void agentRules()
    {
        auto ws = Workspace::createDefault(QStringLiteral("Test"));
        const QString id = addAgent(*ws, QStringLiteral("Ada"));
        QVERIFY(!id.isEmpty());
        QCOMPARE(ws->agent(id)->roomId, Workspace::thunderheadRoomId()); // starts in the hub

        Agent bad = *ws->agent(id);
        bad.roleId = QStringLiteral("nonexistent");
        QVERIFY(!ws->updateAgent(bad));

        bad = *ws->agent(id);
        bad.permissions.gitActions = { QStringLiteral("force-push") };
        QVERIFY(!ws->updateAgent(bad));

        bad = *ws->agent(id);
        bad.permissions.spendLimitUsd = -1.0;
        QVERIFY(!ws->updateAgent(bad));

        // A role in use cannot be removed.
        QVERIFY(!ws->removeRole(QStringLiteral("coder")));
        QVERIFY(ws->removeRole(QStringLiteral("researcher")));
    }

    void taskRules()
    {
        auto ws = Workspace::createDefault(QStringLiteral("Test"));
        const QString room = addProject(*ws, QStringLiteral("Script"));

        QVERIFY(addTask(*ws, Workspace::thunderheadRoomId(), QStringLiteral("Hub task")).isEmpty());
        QVERIFY(addTask(*ws, room, QString()).isEmpty()); // needs a title
        QVERIFY(addTask(*ws, room, QStringLiteral("T"), QStringLiteral("ghost")).isEmpty());

        const QString id = addTask(*ws, room, QStringLiteral("Write it"));
        QVERIFY(!id.isEmpty());
        const Task added = *ws->task(id);
        QVERIFY(added.createdAt.isValid());
        QCOMPARE(added.createdAt.timeSpec(), Qt::UTC);
        QCOMPARE(added.status, TaskStatus::Backlog);
    }

    void updateTaskKeepsCreationTime()
    {
        auto ws = Workspace::createDefault(QStringLiteral("Test"));
        const QString room = addProject(*ws, QStringLiteral("Script"));
        const QString id = addTask(*ws, room, QStringLiteral("Write it"));
        const QDateTime created = ws->task(id)->createdAt;

        Task t = *ws->task(id);
        t.status = TaskStatus::Done;
        t.createdAt = created.addDays(-5); // attempts to change creation time are ignored
        QVERIFY(ws->updateTask(t));
        QCOMPARE(ws->task(id)->createdAt, created);
        QCOMPARE(ws->task(id)->status, TaskStatus::Done);
        QVERIFY(ws->task(id)->updatedAt >= created);
    }

    void removingRoomCascades()
    {
        auto ws = Workspace::createDefault(QStringLiteral("Test"));
        const QString room = addProject(*ws, QStringLiteral("Script"));
        const QString other = addProject(*ws, QStringLiteral("Other"));
        ws->connectRooms(Workspace::thunderheadRoomId(), room);
        ws->connectRooms(room, other);
        const QString agent = addAgent(*ws, QStringLiteral("Ada"), room);
        addTask(*ws, room, QStringLiteral("One"), agent);
        addTask(*ws, room, QStringLiteral("Two"));
        const QString kept = addTask(*ws, other, QStringLiteral("Elsewhere"));

        QSignalSpy removed(ws.get(), &Workspace::entityRemoved);
        QVERIFY(ws->removeRoom(room));

        QVERIFY(!ws->room(room));
        QCOMPARE(ws->tasks().size(), 1);
        QVERIFY(ws->task(kept));
        QVERIFY(ws->hallways().isEmpty());
        QCOMPARE(ws->agent(agent)->roomId, Workspace::thunderheadRoomId());
        QCOMPARE(removed.size(), 2 + 2 + 1); // two tasks, two hallways, the room
        QVERIFY(ws->validate().isEmpty());
    }

    void removingAgentUnassignsTasks()
    {
        auto ws = Workspace::createDefault(QStringLiteral("Test"));
        const QString room = addProject(*ws, QStringLiteral("Script"));
        const QString agent = addAgent(*ws, QStringLiteral("Ada"), room);
        const QString task = addTask(*ws, room, QStringLiteral("One"), agent);

        QVERIFY(ws->removeAgent(agent));
        QVERIFY(ws->task(task)->assigneeId.isEmpty());
        QVERIFY(ws->validate().isEmpty());
    }

    void exampleWorkspaceIsValid()
    {
        auto ws = createExampleWorkspace(QStringLiteral("Example"));
        QCOMPARE(ws->validate(), QStringList());
        QCOMPARE(ws->rooms().size(), 3);
        QCOMPARE(ws->hallways().size(), 2);
        QCOMPARE(ws->agents().size(), 4);
        QCOMPARE(ws->tasks().size(), 4);
    }

    void enumNamesRoundTrip()
    {
        for (TaskStatus s : { TaskStatus::Backlog, TaskStatus::Todo, TaskStatus::InProgress,
                 TaskStatus::Review, TaskStatus::Done, TaskStatus::Blocked }) {
            TaskStatus back = TaskStatus::Backlog;
            QVERIFY(fromName(nameOf(s), &back));
            QCOMPARE(back, s);
        }
        TaskStatus untouched = TaskStatus::Review;
        QVERIFY(!fromName(QStringLiteral("finished"), &untouched));
        QCOMPARE(untouched, TaskStatus::Review);
        QCOMPARE(nameOf(TaskStatus::InProgress), QStringLiteral("in_progress"));
    }
};

QTEST_GUILESS_MAIN(TestWorkspace)
#include "tst_workspace.moc"
