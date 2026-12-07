// The Thunderhead's tools and plumbing without its Claude Code process:
// project memory updates, the message bus, the permission bridge for agents
// on Claude Code, the management tools, and how turns are put together.

#include "core/bus/MessageBus.h"
#include "core/mcp/McpServer.h"
#include "core/memory/ProjectMemory.h"
#include "core/model/ExampleWorkspace.h"
#include "core/model/Workspace.h"
#include "core/persistence/WorkspaceStore.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/runtime/RuntimeManager.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/spending/SpendLedger.h"
#include "core/thunderhead/PermissionBridge.h"
#include "core/thunderhead/Thunderhead.h"
#include "core/thunderhead/ThunderheadSession.h"
#include "support/FakeChatServer.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace thunderhead::core;

namespace {

const QString kScript = QStringLiteral("example-python-script");
const QString kResearch = QStringLiteral("example-research");
const QString kAda = QStringLiteral("example-ada");
const QString kLovelace = QStringLiteral("example-lovelace");

struct Fixture {
    QTemporaryDir wsDir;
    QTemporaryDir project;
    std::unique_ptr<Workspace> ws = createExampleWorkspace(QStringLiteral("Tools"));
    ActivityMonitor monitor;
    ApprovalQueue approvals;
    SafetySwitch safety;
    SpendLedger ledger;
    ProviderRegistry providers;
    FakeChatServer server;
    std::unique_ptr<RuntimeManager> runtime;
    std::unique_ptr<Thunderhead> th;

    Fixture()
    {
        Room room = *ws->room(kScript);
        room.location = { LocationKind::Local, project.path() };
        ws->updateRoom(room);
        ProviderConfig ollama = *providers.provider(QStringLiteral("ollama"));
        ollama.baseUrl = server.baseUrl();
        providers.update(ollama);
        runtime = std::make_unique<RuntimeManager>(
            *ws, wsDir.path(), &monitor, &approvals, &safety, &ledger, &providers);
        ThunderheadContext context;
        context.workspace = ws.get();
        context.workspaceDir = wsDir.path();
        context.monitor = &monitor;
        context.approvals = &approvals;
        context.safety = &safety;
        context.ledger = &ledger;
        context.providers = &providers;
        context.runtime = runtime.get();
        th = std::make_unique<Thunderhead>(context);
    }
    ~Fixture()
    {
        th.reset();
        runtime.reset();
    }

    McpClient client(const QString& agentId = Workspace::thunderheadRoomId()) const
    {
        McpClient c;
        c.agentId = agentId;
        return c;
    }
    McpCall* start(const QString& tool, const QJsonObject& args,
        const QString& agentId = Workspace::thunderheadRoomId())
    {
        return th->mcpServer()->call(client(agentId), tool, args);
    }
    // Calls a tool and waits for its answer.
    QString call(const QString& tool, const QJsonObject& args, bool* isError = nullptr,
        const QString& agentId = Workspace::thunderheadRoomId())
    {
        McpCall* c = start(tool, args, agentId);
        if (!c)
            return QStringLiteral("(no such tool)");
        QSignalSpy finished(c, &McpCall::finished);
        if (!finished.wait(5000))
            return QStringLiteral("(no answer)");
        if (isError)
            *isError = finished.first().at(1).toBool();
        return finished.first().at(0).toString();
    }
    static QString idOf(const QString& result)
    {
        return QJsonDocument::fromJson(result.toUtf8())
            .object()
            .value(QStringLiteral("id"))
            .toString();
    }
};

} // namespace

class TestThunderheadTools : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // ---------------------------------------------------------------- Memory

    void memoryRecordsFinishedTasks()
    {
        Room room;
        room.name = QStringLiteral("Script");
        room.description = QStringLiteral("A script.");
        QString memory = ProjectMemory::initialText(room);
        memory = ProjectMemory::withDoneEntry(memory, QStringLiteral("Wrote main.py"));
        memory = ProjectMemory::withDoneEntry(memory, QStringLiteral("Added tests\nfor it"));
        const QString done
            = ProjectMemory::section(memory, QString::fromLatin1(ProjectMemory::kDone));
        QCOMPARE(done, QStringLiteral("- Wrote main.py\n- Added tests for it"));
        // Other sections are untouched.
        QCOMPARE(ProjectMemory::section(memory, QString::fromLatin1(ProjectMemory::kGoal)),
            QStringLiteral("A script."));
        QVERIFY(ProjectMemory::section(memory, QString::fromLatin1(ProjectMemory::kNext))
                    .contains(QStringLiteral("Nothing yet")));

        // Past the cap, the oldest entries go; the newest stays.
        QString big = memory;
        for (int i = 0; i < 40; ++i)
            big = ProjectMemory::withDoneEntry(
                big, QStringLiteral("Entry %1 ").arg(i) + QString(80, QLatin1Char('x')), 2048);
        QVERIFY(!ProjectMemory::exceedsCap(big, 2048));
        const QString kept = ProjectMemory::section(big, QString::fromLatin1(ProjectMemory::kDone));
        QVERIFY(kept.contains(QStringLiteral("Entry 39")));
        QVERIFY(!kept.contains(QStringLiteral("Wrote main.py")));
        QVERIFY(ProjectMemory::nearCap(big, 2048));

        // A missing section is added at the end.
        const QString added = ProjectMemory::withSection(
            QStringLiteral("# X\n\n## Goal\nG\n"), QStringLiteral("Next"), QStringLiteral("- a"));
        QCOMPARE(ProjectMemory::section(added, QStringLiteral("Next")), QStringLiteral("- a"));
        QCOMPARE(ProjectMemory::section(added, QStringLiteral("Goal")), QStringLiteral("G"));
    }

    // ---------------------------------------------------------------- Bus

    void messagesTravelAlongOpenHallways()
    {
        Fixture f;
        MessageBus* bus = f.th->bus();
        QSignalSpy traffic(&f.monitor, &ActivityMonitor::trafficReported);
        QString error;
        const QString id = bus->send(kAda, kResearch, QStringLiteral("Which library?"), &error);
        QVERIFY2(!id.isEmpty(), qPrintable(error));
        QCOMPARE(traffic.size(), 1); // one hallway: script -> research
        QCOMPARE(bus->inbox(kResearch).size(), 1);

        // Traffic between teams reaches the Thunderhead as a digest.
        const QList<HallwayEvent> digest = bus->takeDigest();
        QCOMPARE(digest.size(), 1);
        QVERIFY(digest.first().describe(*f.ws).contains(QStringLiteral("Which library?")));
        QVERIFY(bus->takeDigest().isEmpty());

        // Read messages cannot be vetoed; unread ones can.
        QCOMPARE(bus->takeInbox(kResearch).size(), 1);
        QVERIFY(bus->inbox(kResearch).isEmpty());
        QVERIFY(!bus->veto(id, QStringLiteral("late"), &error));
        const QString second = bus->send(kAda, kResearch, QStringLiteral("Use requests."), &error);
        QVERIFY(bus->veto(second.left(8), QStringLiteral("Not needed"), &error));
        QVERIFY(bus->takeInbox(kResearch).isEmpty());
        const QList<HallwayEvent> vetoed = bus->takeDigest();
        QCOMPARE(vetoed.size(), 1);
        QVERIFY(vetoed.first().describe(*f.ws).contains(QStringLiteral("vetoed")));

        // A closed hallway blocks the route.
        Hallway h = *f.ws->hallway(f.ws->hallwaysOf(kResearch).first().id);
        h.open = false;
        QVERIFY(f.ws->updateHallway(h));
        QVERIFY(bus->send(kAda, kResearch, QStringLiteral("x"), &error).isEmpty());
        QVERIFY(error.contains(QStringLiteral("no open hallway")));

        // Messages to the Thunderhead are not in its digest (it gets them at once).
        QVERIFY(!bus->send(kAda, Workspace::thunderheadRoomId(), QStringLiteral("Help"), &error)
                     .isEmpty());
        QVERIFY(bus->takeDigest().isEmpty());

        f.safety.setPaused(true);
        QVERIFY(bus->send(kAda, kScript, QStringLiteral("x"), &error).isEmpty());
    }

    // ---------------------------------------------------------------- Bridge

    void claudeCodeRequestsMapOntoActions()
    {
        using M = PermissionBridge::Mapping;
        const QString dir = QStringLiteral("/p/project");
        M m = PermissionBridge::map(kAda, dir, QStringLiteral("Bash"),
            { { QStringLiteral("command"), QStringLiteral("pytest -q tests") } });
        QCOMPARE(m.action.kind, ActionKind::RunCommand);
        QCOMPARE(m.action.program, QStringLiteral("pytest"));
        QCOMPARE(
            m.action.arguments, QStringList({ QStringLiteral("-q"), QStringLiteral("tests") }));
        QVERIFY(m.askReason.isEmpty());

        m = PermissionBridge::map(kAda, dir, QStringLiteral("Bash"),
            { { QStringLiteral("command"), QStringLiteral("git commit -m \"Fix it\"") } });
        QCOMPARE(m.action.kind, ActionKind::Git);
        QCOMPARE(m.action.gitAction, QStringLiteral("commit"));
        QCOMPARE(
            m.action.arguments, QStringList({ QStringLiteral("-m"), QStringLiteral("Fix it") }));

        m = PermissionBridge::map(kAda, dir, QStringLiteral("Bash"),
            { { QStringLiteral("command"), QStringLiteral("git status -c core.pager=evil") } });
        QVERIFY(!m.denyReason.isEmpty());

        for (const char* compound : { "pytest && rm -rf /", "cat a | sh", "echo $(id)",
                 "pytest > out.txt", "FOO=1 pytest" }) {
            m = PermissionBridge::map(kAda, dir, QStringLiteral("Bash"),
                { { QStringLiteral("command"), QString::fromLatin1(compound) } });
            QVERIFY2(!m.askReason.isEmpty(), compound);
            QVERIFY(m.action.program.isEmpty()); // so "always allow" cannot remember it
        }

        m = PermissionBridge::map(kAda, dir, QStringLiteral("Edit"),
            { { QStringLiteral("file_path"), QStringLiteral("/etc/hosts") } });
        QCOMPARE(m.action.kind, ActionKind::WriteFile);
        QCOMPARE(m.action.path, QStringLiteral("/etc/hosts"));
        m = PermissionBridge::map(kAda, dir, QStringLiteral("Read"),
            { { QStringLiteral("file_path"), QStringLiteral("x.py") } });
        QCOMPARE(m.action.kind, ActionKind::ReadFile);
        m = PermissionBridge::map(kAda, dir, QStringLiteral("WebFetch"),
            { { QStringLiteral("url"), QStringLiteral("https://docs.python.org/3/") } });
        QCOMPARE(m.action.kind, ActionKind::Network);
        QCOMPARE(m.action.host, QStringLiteral("docs.python.org"));
        QVERIFY(!PermissionBridge::map(kAda, dir, QStringLiteral("WebSearch"), {})
                     .denyReason.isEmpty());
        QVERIFY(
            PermissionBridge::map(kAda, dir, QStringLiteral("mcp__thunderhead__send_message"), {})
                .allowOutright);
        m = PermissionBridge::map(kAda, dir, QStringLiteral("SomethingNew"), {});
        QCOMPARE(m.action.kind, ActionKind::Other);

        QCOMPARE(PermissionBridge::splitCommand(QStringLiteral("a 'b c' \"d\"  e")),
            QStringList({ QStringLiteral("a"), QStringLiteral("b c"), QStringLiteral("d"),
                QStringLiteral("e") }));
        const QJsonObject allow = QJsonDocument::fromJson(
            PermissionBridge::allowAnswer({ { QStringLiteral("command"), QStringLiteral("ls") } })
                .toUtf8())
                                      .object();
        QCOMPARE(allow.value(QStringLiteral("behavior")).toString(), QStringLiteral("allow"));
        QCOMPARE(
            allow.value(QStringLiteral("updatedInput")).toObject().value(QStringLiteral("command")),
            QStringLiteral("ls"));
    }

    void approveToolAsksTheUserWhenNeeded()
    {
        Fixture f;
        Agent ada = *f.ws->agent(kAda);
        ada.permissions.allowedCommands = { QStringLiteral("pytest") };
        QVERIFY(f.ws->updateAgent(ada));
        auto behavior = [](const QString& answer) {
            return QJsonDocument::fromJson(answer.toUtf8())
                .object()
                .value(QStringLiteral("behavior"))
                .toString();
        };
        auto bash = [](const QString& command) {
            return QJsonObject { { QStringLiteral("tool_name"), QStringLiteral("Bash") },
                { QStringLiteral("input"),
                    QJsonObject { { QStringLiteral("command"), command } } } };
        };

        // On its list: allowed at once. Editing inside the project: allowed.
        QCOMPARE(behavior(f.call(
                     QStringLiteral("approve"), bash(QStringLiteral("pytest -q")), nullptr, kAda)),
            QStringLiteral("allow"));
        QCOMPARE(behavior(f.call(QStringLiteral("approve"),
                     { { QStringLiteral("tool_name"), QStringLiteral("Write") },
                         { QStringLiteral("input"),
                             QJsonObject { { QStringLiteral("file_path"),
                                 QDir(f.project.path()).filePath(QStringLiteral("a.py")) } } } },
                     nullptr, kAda)),
            QStringLiteral("allow"));

        // Not on its list: waits for the user.
        McpCall* call
            = f.start(QStringLiteral("approve"), bash(QStringLiteral("pip install x")), kAda);
        QSignalSpy finished(call, &McpCall::finished);
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        QCOMPARE(f.monitor.activity(kAda).state, AgentState::WaitingApproval);
        QVERIFY(finished.isEmpty());
        QVERIFY(f.approvals.approve(f.approvals.pending().first().id));
        QCOMPARE(finished.size(), 1);
        QCOMPARE(behavior(finished.first().at(0).toString()), QStringLiteral("allow"));

        // Denied: the agent is told not to retry.
        call = f.start(QStringLiteral("approve"), bash(QStringLiteral("pip install y")), kAda);
        QSignalSpy finished2(call, &McpCall::finished);
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        QVERIFY(f.approvals.deny(f.approvals.pending().first().id, QStringLiteral("not now")));
        QCOMPARE(behavior(finished2.first().at(0).toString()), QStringLiteral("deny"));
        QVERIFY(finished2.first().at(0).toString().contains(QStringLiteral("not now")));

        // A whole command line asks even when its first program is allowed.
        call = f.start(QStringLiteral("approve"), bash(QStringLiteral("pytest; rm -rf ~")), kAda);
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        QVERIFY(f.approvals.pending().first().action.describe().contains(QStringLiteral("rm -rf")));
        PermissionProfile probe;
        QVERIFY(!PermissionEnforcer::grant(probe, f.approvals.pending().first().action));

        // If the agent stops waiting, its request goes away.
        call->cancel();
        QCOMPARE(f.approvals.pendingCount(), 0);

        // Paused: refused without asking.
        f.safety.setPaused(true);
        QCOMPARE(behavior(f.call(
                     QStringLiteral("approve"), bash(QStringLiteral("pytest")), nullptr, kAda)),
            QStringLiteral("deny"));
        QCOMPARE(f.approvals.pendingCount(), 0);
    }

    // ---------------------------------------------------------------- Tools

    void managementToolsReadAndEditTheBoard()
    {
        Fixture f;
        bool isError = false;
        const QJsonObject summary
            = QJsonDocument::fromJson(f.call(QStringLiteral("list_workspace"), {}).toUtf8())
                  .object();
        QCOMPARE(summary.value(QStringLiteral("workspace")).toString(), QStringLiteral("Tools"));
        QCOMPARE(summary.value(QStringLiteral("rooms")).toArray().size(), 3);
        QCOMPARE(summary.value(QStringLiteral("agents")).toArray().size(), 4);
        QVERIFY(QJsonDocument(summary).toJson().contains("qwen2.5-coder:14b"));

        // By id or by name.
        QString result = f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), QStringLiteral("Python Script") },
                { QStringLiteral("title"), QStringLiteral("Add --help") },
                { QStringLiteral("description"), QStringLiteral("Document the options.") },
                { QStringLiteral("assignee"), QStringLiteral("ada") } },
            &isError);
        QVERIFY2(!isError, qPrintable(result));
        const QString taskId = Fixture::idOf(result);
        const Task* task = f.ws->task(taskId);
        QVERIFY(task);
        QCOMPARE(task->roomId, kScript);
        QCOMPARE(task->assigneeId, kAda);
        QCOMPARE(task->status, TaskStatus::Todo);

        f.call(QStringLiteral("update_task"),
            { { QStringLiteral("task"), taskId },
                { QStringLiteral("status"), QStringLiteral("review") } },
            &isError);
        QVERIFY(!isError);
        QCOMPARE(f.ws->task(taskId)->status, TaskStatus::Review);
        result = f.call(QStringLiteral("update_task"),
            { { QStringLiteral("task"), taskId },
                { QStringLiteral("status"), QStringLiteral("finished") } },
            &isError);
        QVERIFY(isError);

        // Project memory: capped.
        result = f.call(QStringLiteral("update_project_memory"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("content"), QString(9000, QLatin1Char('x')) } },
            &isError);
        QVERIFY(isError);
        QVERIFY(result.contains(QStringLiteral("Condense")));
        f.call(QStringLiteral("update_project_memory"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("content"), QStringLiteral("# Script\n## Goal\nA CLI.\n") } },
            &isError);
        QVERIFY(!isError);
        QCOMPARE(
            f.call(QStringLiteral("read_project_memory"), { { QStringLiteral("room"), kScript } }),
            QStringLiteral("# Script\n## Goal\nA CLI.\n"));

        // Paused: nothing changes.
        f.safety.setPaused(true);
        result = f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("title"), QStringLiteral("x") } },
            &isError);
        QVERIFY(isError);
        QVERIFY(result.contains(QStringLiteral("paused")));
    }

    void assignTaskMovesAndStartsTheAgent()
    {
        Fixture f;
        f.server.enqueue(
            FakeChatServer::toolCall(QStringLiteral("c1"), QStringLiteral("complete_task"),
                { { QStringLiteral("summary"), QStringLiteral("Researched argparse") } }));
        // A message waiting in the room is handed to the agent with its task.
        QString error;
        QVERIFY(!f.th->bus()
                     ->send(kAda, kScript, QStringLiteral("Prefer argparse."), &error)
                     .isEmpty());

        bool isError = false;
        const QString taskId = Fixture::idOf(f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("title"), QStringLiteral("Pick a parser") } },
            &isError));
        QSignalSpy ended(f.runtime.get(), &RuntimeManager::runEnded);
        const QString result = f.call(QStringLiteral("assign_task"),
            { { QStringLiteral("task"), taskId },
                { QStringLiteral("agent"), QStringLiteral("Lovelace") } },
            &isError);
        QVERIFY2(!isError, qPrintable(result));
        // Lovelace walked from the research room to the script room.
        QCOMPARE(f.ws->agent(kLovelace)->roomId, kScript);
        QCOMPARE(f.th->bus()->log().last().kind, TrafficKind::AgentTransfer);
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 15000);
        QCOMPARE(f.ws->task(taskId)->status, TaskStatus::Done);
        QVERIFY(f.server.requests.first()
                    .value(QStringLiteral("messages"))
                    .toArray()
                    .at(1)
                    .toObject()
                    .value(QStringLiteral("content"))
                    .toString()
                    .contains(QStringLiteral("Prefer argparse.")));

        // The finished task went into the project's memory, and the
        // Thunderhead was told (in its chat, for its next turn).
        const QString memory = WorkspaceStore::readMemory(f.wsDir.path(), kScript);
        QVERIFY2(ProjectMemory::section(memory, QString::fromLatin1(ProjectMemory::kDone))
                     .contains(QStringLiteral("Pick a parser: Researched argparse (Lovelace)")),
            qPrintable(memory));
        QVERIFY(f.th->session()->hasPendingTurn());
        QVERIFY(f.th->chat()->entries().last().text.contains(QStringLiteral("completed")));

        // Busy or unreachable agents cannot be assigned.
        Hallway h = *f.ws->hallway(f.ws->hallwaysOf(kResearch).first().id);
        h.open = false;
        QVERIFY(f.ws->updateHallway(h));
        const QString t2 = Fixture::idOf(f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), kResearch },
                { QStringLiteral("title"), QStringLiteral("x") } }));
        f.call(QStringLiteral("assign_task"),
            { { QStringLiteral("task"), t2 }, { QStringLiteral("agent"), kAda } }, &isError);
        QVERIFY(isError);
        QCOMPARE(f.ws->agent(kAda)->roomId, kScript);
    }

    void newTeamsAndWiderPermissionsAskFirst()
    {
        Fixture f;
        QTemporaryDir base;
        const QString folder = QDir(base.path()).filePath(QStringLiteral("calc"));

        // Denied: nothing is created.
        McpCall* call = f.start(QStringLiteral("create_team"),
            { { QStringLiteral("name"), QStringLiteral("Calculator") },
                { QStringLiteral("goal"), QStringLiteral("A calculator CLI") },
                { QStringLiteral("folder"), folder } });
        QSignalSpy denied(call, &McpCall::finished);
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        const ApprovalRequest request = f.approvals.pending().first();
        QCOMPARE(request.action.kind, ActionKind::CreateTeam);
        QCOMPARE(request.action.agentId, Workspace::thunderheadRoomId());
        QVERIFY(request.action.describe().contains(QStringLiteral("Calculator")));
        QCOMPARE(
            f.monitor.activity(Workspace::thunderheadRoomId()).state, AgentState::WaitingApproval);
        // It shows in the chat as a card, too.
        QCOMPARE(f.th->chat()->entries().last().kind, ChatEntry::Kind::Approval);
        QCOMPARE(f.th->chat()->entries().last().approvalId, request.id);
        QVERIFY(f.approvals.deny(request.id));
        QVERIFY(denied.first().at(1).toBool());
        QCOMPARE(f.ws->rooms().size(), 3);

        // Approved: room, hallway, folder and memory.
        call = f.start(QStringLiteral("create_team"),
            { { QStringLiteral("name"), QStringLiteral("Calculator") },
                { QStringLiteral("goal"), QStringLiteral("A calculator CLI") },
                { QStringLiteral("folder"), folder } });
        QSignalSpy approved(call, &McpCall::finished);
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        QVERIFY(f.approvals.approve(f.approvals.pending().first().id));
        QVERIFY2(!approved.first().at(1).toBool(), qPrintable(approved.first().at(0).toString()));
        const QString roomId = Fixture::idOf(approved.first().at(0).toString());
        const Room* room = f.ws->room(roomId);
        QVERIFY(room);
        QCOMPARE(room->location.path, folder);
        QVERIFY(QFileInfo(folder).isDir());
        QCOMPARE(f.ws->hallwaysOf(roomId).size(), 1);
        QVERIFY(f.ws->hallwaysOf(roomId).first().touches(Workspace::thunderheadRoomId()));
        QVERIFY(WorkspaceStore::readMemory(f.wsDir.path(), roomId)
                    .contains(QStringLiteral("A calculator CLI")));
        // Not on top of another room.
        for (const Room& other : f.ws->rooms()) {
            if (other.id != roomId)
                QVERIFY(other.position != room->position);
        }

        // A new agent: no approval without extra permissions...
        bool isError = false;
        QString result = f.call(QStringLiteral("create_agent"),
            { { QStringLiteral("room"), roomId },
                { QStringLiteral("name"), QStringLiteral("Turing") },
                { QStringLiteral("role"), QStringLiteral("coder") },
                { QStringLiteral("provider"), QStringLiteral("ollama") } },
            &isError);
        QVERIFY2(!isError, qPrintable(result));
        const QString turing = Fixture::idOf(result);
        QCOMPARE(f.ws->agent(turing)->roomId, roomId);
        QCOMPARE(f.approvals.pendingCount(), 0);

        // ...narrowing never asks; widening does.
        f.call(QStringLiteral("set_agent_permissions"),
            { { QStringLiteral("agent"), turing },
                { QStringLiteral("git_actions"), QJsonArray { QStringLiteral("status") } } },
            &isError);
        QVERIFY(!isError);
        QCOMPARE(
            f.ws->agent(turing)->permissions.gitActions, QStringList { QStringLiteral("status") });
        call = f.start(QStringLiteral("set_agent_permissions"),
            { { QStringLiteral("agent"), turing },
                { QStringLiteral("commands"),
                    QJsonArray { QStringLiteral("python"), QStringLiteral("pytest") } } });
        QSignalSpy widened(call, &McpCall::finished);
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        QVERIFY(f.ws->agent(turing)->permissions.allowedCommands.isEmpty());
        QVERIFY(f.approvals.approve(f.approvals.pending().first().id));
        QVERIFY(!widened.first().at(1).toBool());
        QCOMPARE(f.ws->agent(turing)->permissions.allowedCommands,
            QStringList({ QStringLiteral("python"), QStringLiteral("pytest") }));

        // Paid providers are not offered yet.
        ProviderConfig paid;
        paid.id = QStringLiteral("paid");
        paid.displayName = QStringLiteral("Paid");
        paid.kind = ProviderKind::OpenAICompatible;
        paid.billing = BillingKind::ApiKey;
        paid.baseUrl = QStringLiteral("https://api.example.invalid/v1");
        QVERIFY(f.providers.add(paid));
        f.call(QStringLiteral("create_agent"),
            { { QStringLiteral("room"), roomId }, { QStringLiteral("name"), QStringLiteral("X") },
                { QStringLiteral("role"), QStringLiteral("coder") },
                { QStringLiteral("provider"), QStringLiteral("paid") } },
            &isError);
        QVERIFY(isError);

        // A generic request for a real-world action waits for the user.
        call = f.start(QStringLiteral("request_approval"),
            { { QStringLiteral("action"), QStringLiteral("Publish to PyPI") },
                { QStringLiteral("reason"), QStringLiteral("You asked for a release") } });
        QSignalSpy generic(call, &McpCall::finished);
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        QCOMPARE(f.approvals.pending().first().action.kind, ActionKind::Other);
        QVERIFY(f.approvals.approve(f.approvals.pending().first().id));
        QVERIFY(generic.first().at(0).toString().startsWith(QStringLiteral("Approved")));
    }

    void workersCanMessageTheThunderhead()
    {
        Fixture f;
        bool isError = false;
        // Worker tools are hidden from the Thunderhead and the other way round.
        QCOMPARE(f.call(QStringLiteral("ask_thunderhead"), {}), QStringLiteral("(no such tool)"));
        QCOMPARE(f.call(QStringLiteral("create_task"), {}, nullptr, kAda),
            QStringLiteral("(no such tool)"));

        f.call(QStringLiteral("ask_thunderhead"),
            { { QStringLiteral("question"), QStringLiteral("Python 3.12 or 3.13?") } }, &isError,
            kAda);
        QVERIFY(!isError);
        QVERIFY(
            f.th->chat()->entries().last().text.contains(QStringLiteral("Python 3.12 or 3.13?")));
        QVERIFY(f.th->session()->hasPendingTurn());

        f.call(QStringLiteral("send_message"),
            { { QStringLiteral("to_room"), QStringLiteral("Research") },
                { QStringLiteral("text"), QStringLiteral("Look up argparse") } },
            &isError, kAda);
        QVERIFY(!isError);
        // Between teams: in the digest for the Thunderhead's next turn.
        const QString turn = f.th->session()->takeTurnText();
        QVERIFY(turn.contains(QStringLiteral("[Events since your last turn]")));
        QVERIFY(turn.contains(QStringLiteral("Python 3.12 or 3.13?")));
        QVERIFY(turn.contains(QStringLiteral("[Hallway messages between teams]")));
        QVERIFY(turn.contains(QStringLiteral("Look up argparse")));
        QVERIFY(!f.th->session()->hasPendingTurn());
    }

    // ---------------------------------------------------------------- Session

    void sessionArgumentsAndTurns()
    {
        ThunderheadSession::Launch launch;
        launch.model = QStringLiteral("opus");
        QStringList args = ThunderheadSession::buildArguments(launch, QStringLiteral("abc"), false,
            QStringLiteral("/w/charter.md"), QStringLiteral("/t/mcp.json"));
        const QString joined = args.join(QLatin1Char(' '));
        QVERIFY(joined.contains(QStringLiteral("--input-format stream-json")));
        QVERIFY(joined.contains(QStringLiteral("--output-format stream-json")));
        QVERIFY(args.contains(QStringLiteral("--strict-mcp-config")));
        QVERIFY(joined.contains(QStringLiteral("--permission-mode dontAsk")));
        QVERIFY(joined.contains(QStringLiteral("--allowedTools mcp__thunderhead")));
        QVERIFY(args.at(args.indexOf(QStringLiteral("--disallowedTools")) + 1)
                    .contains(QStringLiteral("Bash")));
        QVERIFY(joined.contains(QStringLiteral("--model opus")));
        QVERIFY(joined.contains(QStringLiteral("--session-id abc")));
        QVERIFY(!args.contains(QStringLiteral("--resume")));
        args = ThunderheadSession::buildArguments(
            launch, QStringLiteral("abc"), true, QStringLiteral("c"), QStringLiteral("m"));
        QVERIFY(args.join(QLatin1Char(' ')).contains(QStringLiteral("--resume abc")));

        // Events alone do not start it; they wait for your first message.
        QTemporaryDir dir;
        ThunderheadSession session(dir.path(), nullptr, nullptr);
        int prepared = 0;
        session.setPrepare([&prepared](ThunderheadSession::Launch*, QString* error) {
            ++prepared;
            *error = QStringLiteral("not in this test");
            return false;
        });
        session.setBatchDelay(10);
        session.notify(QStringLiteral("Ada completed a task"), true);
        QTest::qWait(100);
        QCOMPARE(prepared, 0);
        QVERIFY(session.hasPendingTurn());

        // Your message starts it (here: it cannot, and says why).
        session.sendUserMessage(QStringLiteral("Hello"));
        QTRY_COMPARE(prepared, 1);
        QCOMPARE(session.status(), ThunderheadSession::Status::Error);
        QCOMPARE(session.chat()->entries().last().kind, ChatEntry::Kind::Error);
        QVERIFY(session.chat()->entries().last().text.contains(QStringLiteral("not in this test")));

        // The chat is saved with the workspace.
        QVERIFY(session.chat()->save());
        ChatLog reloaded;
        reloaded.setFile(QDir(dir.path()).filePath(QStringLiteral("chat.json")));
        QCOMPARE(reloaded.entries(), session.chat()->entries());

        QVERIFY(Thunderhead::charter(QStringLiteral("Home")).contains(QStringLiteral("\"Home\"")));
    }
};

QTEST_MAIN(TestThunderheadTools)
#include "tst_thunderheadtools.moc"
