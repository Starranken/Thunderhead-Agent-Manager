// End-to-end task runs through the RuntimeManager: a model-API agent against
// a scripted fake server, and a Claude Code agent against a fake CLI.

#include "core/model/ExampleWorkspace.h"
#include "core/model/Workspace.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/runtime/ClaudeCodeRun.h"
#include "core/runtime/RuntimeManager.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/spending/SpendLedger.h"
#include "support/FakeChatServer.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace thunderhead::core;

namespace {

const QString kAda = QStringLiteral("example-ada"); // ollama
const QString kScript = QStringLiteral("example-python-script");
const QString kWriteTask = QStringLiteral("example-task-write"); // assigned to Ada

struct Fixture {
    QTemporaryDir root;
    QString project;
    std::unique_ptr<Workspace> ws = createExampleWorkspace(QStringLiteral("Runs"));
    ActivityMonitor monitor;
    ApprovalQueue approvals;
    SafetySwitch safety;
    SpendLedger ledger;
    ProviderRegistry providers;
    FakeChatServer server;
    std::unique_ptr<RuntimeManager> manager;
    QList<AgentState> states; // every state Ada passed through

    Fixture()
    {
        project = QDir(root.path()).filePath(QStringLiteral("project"));
        QDir().mkpath(project);
        Room room = *ws->room(kScript);
        room.location = { LocationKind::Local, project };
        ws->updateRoom(room);
        ledger.open(QStringLiteral(":memory:"));
        ProviderConfig ollama = *providers.provider(QStringLiteral("ollama"));
        ollama.baseUrl = server.baseUrl();
        providers.update(ollama);
        manager = std::make_unique<RuntimeManager>(
            *ws, root.path(), &monitor, &approvals, &safety, &ledger, &providers);
        QObject::connect(
            &monitor, &ActivityMonitor::stateChanged, [this](const QString& id, AgentState s) {
                if (id == kAda)
                    states << s;
            });
    }

    QString read(const QString& relative) const
    {
        QFile f(QDir(project).filePath(relative));
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    }

    QString output(const QString& agent) const
    {
        return monitor.activity(agent).recentOutput.join(QLatin1Char('\n'));
    }
};

} // namespace

class TestAgentRun : public QObject {
    Q_OBJECT
private slots:
    // ---------------------------------------------------------------- Model-API agents

    void agentCompletesATaskWithTools()
    {
        Fixture f;
        f.server.enqueue(
            FakeChatServer::toolCall(QStringLiteral("c1"), QStringLiteral("write_file"),
                { { QStringLiteral("path"), QStringLiteral("main.py") },
                    { QStringLiteral("content"), QStringLiteral("print('hello')\n") } }));
        f.server.enqueue(
            FakeChatServer::toolCall(QStringLiteral("c2"), QStringLiteral("run_command"),
                { { QStringLiteral("program"), QStringLiteral("python3") },
                    { QStringLiteral("args"), QJsonArray { QStringLiteral("main.py") } } }));
        f.server.enqueue(
            FakeChatServer::toolCall(QStringLiteral("c3"), QStringLiteral("complete_task"),
                { { QStringLiteral("summary"),
                    QStringLiteral("Wrote main.py, which prints hello.") } }));
        // The command is not on Ada's list: approve it when asked.
        QObject::connect(&f.approvals, &ApprovalQueue::submitted, &f.approvals,
            [&](const QString& id) { f.approvals.approve(id); });

        QSignalSpy ended(f.manager.get(), &RuntimeManager::runEnded);
        QString error;
        QVERIFY2(f.manager->startTask(kWriteTask, &error), qPrintable(error));
        QVERIFY(f.manager->isRunning(kAda));
        QCOMPARE(f.ws->task(kWriteTask)->status, TaskStatus::InProgress);

        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 30000);
        QCOMPARE(ended.first().at(2).value<RunOutcome>(), RunOutcome::Completed);
        QVERIFY(!f.manager->isRunning(kAda));

        const Task* task = f.ws->task(kWriteTask);
        QCOMPARE(task->status, TaskStatus::Done);
        QCOMPARE(task->resultSummary, QStringLiteral("Wrote main.py, which prints hello."));
        QCOMPARE(f.read(QStringLiteral("main.py")), QStringLiteral("print('hello')\n"));

        // The conversation: 3 turns; tool results went back with their ids.
        QCOMPARE(f.server.requests.size(), 3);
        const QJsonArray last
            = f.server.requests.last().value(QStringLiteral("messages")).toArray();
        QCOMPARE(last.first().toObject().value(QStringLiteral("role")).toString(),
            QStringLiteral("system"));
        QVERIFY(last.first()
                    .toObject()
                    .value(QStringLiteral("content"))
                    .toString()
                    .contains(QStringLiteral("Ada")));
        bool sawResult = false;
        for (const QJsonValue& m : last)
            sawResult |= m.toObject().value(QStringLiteral("tool_call_id")).toString()
                == QStringLiteral("c2");
        QVERIFY(sawResult);
        QVERIFY(!f.server.requests.first().value(QStringLiteral("tools")).toArray().isEmpty());

        // Usage went to the ledger, one entry per turn; local means free.
        QCOMPARE(f.ledger.total().requests, 3);
        QCOMPARE(f.ledger.total().inputTokens, qint64(60));
        QCOMPARE(f.ledger.total().costUsd, 0.0);

        // The inspector saw what happened, and the character showed it.
        QVERIFY(f.output(kAda).contains(QStringLiteral("▶ write_file main.py")));
        QVERIFY(f.states.contains(AgentState::Thinking));
        QVERIFY(f.states.contains(AgentState::Working));
        QVERIFY(f.states.contains(AgentState::WaitingApproval));
        QCOMPARE(f.monitor.activity(kAda).state, AgentState::Idle);
    }

    void agentThatOnlyTalksIsNudgedThenBlocked()
    {
        Fixture f;
        for (int i = 0; i < 3; ++i)
            f.server.enqueue(
                FakeChatServer::text(QStringLiteral("I think the script should be simple.\n")));
        QSignalSpy ended(f.manager.get(), &RuntimeManager::runEnded);
        QVERIFY(f.manager->startTask(kWriteTask));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 30000);
        QCOMPARE(ended.first().at(2).value<RunOutcome>(), RunOutcome::Blocked);
        QCOMPARE(f.server.requests.size(), 3); // two nudges
        QCOMPARE(f.ws->task(kWriteTask)->status, TaskStatus::Blocked);
        QVERIFY(f.output(kAda).contains(QStringLiteral("the script should be simple")));
    }

    void unreachableProviderFailsTheRun()
    {
        Fixture f;
        f.server.enqueue(FakeChatServer::error(
            404, QStringLiteral("model \"qwen2.5-coder:14b\" not found, try pulling it first")));
        QSignalSpy ended(f.manager.get(), &RuntimeManager::runEnded);
        QVERIFY(f.manager->startTask(kWriteTask));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 30000);
        QCOMPARE(ended.first().at(2).value<RunOutcome>(), RunOutcome::Failed);
        QVERIFY(ended.first().at(3).toString().contains(QStringLiteral("try pulling it first")));
        QCOMPARE(f.ws->task(kWriteTask)->status, TaskStatus::Blocked);
        QCOMPARE(f.monitor.activity(kAda).state, AgentState::Error);
    }

    void stoppingPutsTheTaskBack()
    {
        Fixture f;
        f.server.setHolding(true); // the model "thinks" until released
        f.server.enqueue(FakeChatServer::text(QStringLiteral("never seen")));
        QSignalSpy ended(f.manager.get(), &RuntimeManager::runEnded);
        QVERIFY(f.manager->startTask(kWriteTask));
        QTRY_COMPARE(f.server.requests.size(), 1);
        f.manager->stopAgent(kAda);
        QCOMPARE(ended.size(), 1);
        QCOMPARE(ended.first().at(2).value<RunOutcome>(), RunOutcome::Stopped);
        QCOMPARE(f.ws->task(kWriteTask)->status, TaskStatus::Todo);
        QCOMPARE(f.monitor.activity(kAda).state, AgentState::Idle);
        f.server.setHolding(false);
    }

    void pausingStopsEveryRun()
    {
        Fixture f;
        f.server.setHolding(true);
        f.server.enqueue(FakeChatServer::text(QStringLiteral("x")));
        QVERIFY(f.manager->startTask(kWriteTask));
        f.safety.setPaused(true);
        QCOMPARE(f.manager->runningCount(), 0);
        QString error;
        QVERIFY(!f.manager->startTask(kWriteTask, &error)); // and nothing new starts
        QVERIFY(error.contains(QStringLiteral("paused")));
        f.server.setHolding(false);
    }

    void refusesWhatCannotRun()
    {
        Fixture f;
        QString error;

        // Already running.
        f.server.setHolding(true);
        f.server.enqueue(FakeChatServer::text(QStringLiteral("x")));
        QVERIFY(f.manager->startTask(kWriteTask));
        Task another;
        another.roomId = kScript;
        another.title = QStringLiteral("Another");
        another.assigneeId = kAda;
        QVERIFY(f.ws->addTask(another));
        QVERIFY(!f.manager->startTask(another.id, &error));
        QVERIFY(error.contains(QStringLiteral("already")));
        f.manager->stopAll();
        f.server.setHolding(false);

        // No assignee.
        QVERIFY(!f.manager->startTask(QStringLiteral("example-task-review"), &error));
        QVERIFY(error.contains(QStringLiteral("not assigned")));

        // No project folder.
        Room room = *f.ws->room(kScript);
        room.location.path.clear();
        QVERIFY(f.ws->updateRoom(room));
        QVERIFY(!f.manager->startTask(kWriteTask, &error));
        QVERIFY(error.contains(QStringLiteral("project folder")));
        room.location.path = f.project;
        QVERIFY(f.ws->updateRoom(room));

        // A pay-per-use provider needs its key saved first.
        ProviderConfig paid;
        paid.id = QStringLiteral("openai");
        paid.displayName = QStringLiteral("OpenAI");
        paid.kind = ProviderKind::OpenAICompatible;
        paid.billing = BillingKind::ApiKey;
        paid.baseUrl = QStringLiteral("https://api.openai.com/v1");
        QVERIFY(f.providers.add(paid));
        Agent ada = *f.ws->agent(kAda);
        ada.provider = { QStringLiteral("openai"), QStringLiteral("gpt") };
        QVERIFY(f.ws->updateAgent(ada));
        QVERIFY(!f.manager->startTask(kWriteTask, &error));
        QVERIFY2(error.contains(QStringLiteral("No API key is saved")), qPrintable(error));

        // Unknown provider.
        ada.provider = { QStringLiteral("nope"), QString() };
        QVERIFY(f.ws->updateAgent(ada));
        QVERIFY(!f.manager->startTask(kWriteTask, &error));
        QVERIFY(error.contains(QStringLiteral("not set up")));
    }

    // ---------------------------------------------------------------- Claude Code

    void claudeCodeArgumentsFollowThePermissions()
    {
        Agent agent;
        agent.permissions.allowedCommands = { QStringLiteral("pytest") };
        agent.permissions.gitActions = { QStringLiteral("status"), QStringLiteral("push") };
        agent.permissions.allowedPaths
            = { QStringLiteral("/data/shared"), QStringLiteral("/p/project") };
        const QStringList args = ClaudeCodeRun::buildArguments(agent, QStringLiteral("/p/project"),
            QStringLiteral("opus"), QStringLiteral("/tmp/prompt.txt"));
        const QString joined = args.join(QLatin1Char(' '));

        QVERIFY(args.contains(QStringLiteral("-p")));
        QVERIFY(joined.contains(QStringLiteral("--output-format stream-json")));
        QVERIFY(joined.contains(QStringLiteral("--permission-mode acceptEdits")));
        QVERIFY(args.contains(QStringLiteral("--strict-mcp-config")));
        QVERIFY(args.contains(QStringLiteral("--no-session-persistence")));
        const QString allowed = args.at(args.indexOf(QStringLiteral("--allowedTools")) + 1);
        QVERIFY(allowed.contains(QStringLiteral("Bash(pytest *)")));
        QVERIFY(allowed.contains(QStringLiteral("Bash(git status *)")));
        QVERIFY(!allowed.contains(QStringLiteral("push"))); // never pre-approved
        const QString denied = args.at(args.indexOf(QStringLiteral("--disallowedTools")) + 1);
        QVERIFY(denied.contains(QStringLiteral("Bash(git push *)")));
        QVERIFY(denied.contains(QStringLiteral("WebFetch"))); // no hosts allowed
        QVERIFY(denied.contains(QStringLiteral("WebSearch")));
        QCOMPARE(
            args.count(QStringLiteral("--add-dir")), 1); // the project itself is the working dir
        QVERIFY(joined.contains(QStringLiteral("--model opus")));
        // Without the app's MCP server nothing can be asked...
        QVERIFY(!args.contains(QStringLiteral("--permission-prompt-tool")));
        QVERIFY(!args.contains(QStringLiteral("--mcp-config")));

        // ...with it, permission prompts and messages go there.
        const QStringList withMcp = ClaudeCodeRun::buildArguments(agent,
            QStringLiteral("/p/project"), QStringLiteral("opus"), QStringLiteral("/tmp/prompt.txt"),
            QStringLiteral("/tmp/mcp.json"));
        QCOMPARE(withMcp.at(withMcp.indexOf(QStringLiteral("--permission-prompt-tool")) + 1),
            QStringLiteral("mcp__thunderhead__approve"));
        QCOMPARE(withMcp.at(withMcp.indexOf(QStringLiteral("--mcp-config")) + 1),
            QDir::toNativeSeparators(QStringLiteral("/tmp/mcp.json")));
        QVERIFY(withMcp.contains(QStringLiteral("--strict-mcp-config")));
        const QString allowedWithMcp
            = withMcp.at(withMcp.indexOf(QStringLiteral("--allowedTools")) + 1);
        QVERIFY(allowedWithMcp.contains(QStringLiteral("mcp__thunderhead__send_message")));
        QVERIFY(allowedWithMcp.contains(QStringLiteral("mcp__thunderhead__ask_thunderhead")));
        QVERIFY(!allowedWithMcp.contains(QStringLiteral("approve")));

        // The child's environment: no API keys on a subscription, never via a
        // proxy to the local server.
        qputenv("ANTHROPIC_API_KEY", "sk-test");
        qputenv("NO_PROXY", "example.com");
        const QProcessEnvironment env
            = ClaudeCodeRun::processEnvironment(BillingKind::Subscription);
        qunsetenv("ANTHROPIC_API_KEY");
        qunsetenv("NO_PROXY");
        QVERIFY(!env.contains(QStringLiteral("ANTHROPIC_API_KEY")));
        QCOMPARE(env.value(QStringLiteral("NO_PROXY")),
            QStringLiteral("example.com,127.0.0.1,localhost"));
        QVERIFY(env.value(QStringLiteral("no_proxy")).contains(QStringLiteral("127.0.0.1")));
        QVERIFY(env.value(QStringLiteral("MCP_TOOL_TIMEOUT")).toLongLong() >= 3600000);
    }

    void claudeCodeOutcomes()
    {
        QString summary;
        QCOMPARE(ClaudeCodeRun::outcomeFrom(
                     QStringLiteral("Work.\nTASK COMPLETE: did it"), false, &summary),
            RunOutcome::Completed);
        QCOMPARE(summary, QStringLiteral("did it"));
        QCOMPARE(ClaudeCodeRun::outcomeFrom(
                     QStringLiteral("TASK BLOCKED: need input\n"), false, &summary),
            RunOutcome::Blocked);
        QCOMPARE(summary, QStringLiteral("need input"));
        QCOMPARE(ClaudeCodeRun::outcomeFrom(QStringLiteral("no marker"), true, &summary),
            RunOutcome::Failed);
        QCOMPARE(ClaudeCodeRun::outcomeFrom(QStringLiteral("no marker"), false, &summary),
            RunOutcome::Completed);
    }

    void claudeCodeRunEndToEnd()
    {
        Fixture f;
        ProviderConfig claude = *f.providers.provider(QStringLiteral("claude-code"));
        claude.baseUrl = QStringLiteral(FAKE_CLAUDE_PATH); // the fake CLI
        f.providers.update(claude);
        Agent ada = *f.ws->agent(kAda);
        ada.provider = { QStringLiteral("claude-code"), QString() };
        QVERIFY(f.ws->updateAgent(ada));

        const QString record = QDir(f.root.path()).filePath(QStringLiteral("record.json"));
        qputenv("FAKE_CLAUDE_RECORD", record.toUtf8());
        qputenv("FAKE_CLAUDE_MODE", "complete");
        qputenv("ANTHROPIC_API_KEY", "sk-should-not-reach-claude");

        QSignalSpy ended(f.manager.get(), &RuntimeManager::runEnded);
        QString error;
        QVERIFY2(f.manager->startTask(kWriteTask, &error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 30000);
        qunsetenv("ANTHROPIC_API_KEY");

        QCOMPARE(ended.first().at(2).value<RunOutcome>(), RunOutcome::Completed);
        QCOMPARE(f.ws->task(kWriteTask)->status, TaskStatus::Done);
        QCOMPARE(
            f.ws->task(kWriteTask)->resultSummary, QStringLiteral("Wrote main.py with a CLI."));
        const QString out = f.output(kAda);
        QVERIFY(out.contains(QStringLiteral("I'll write the script.")));
        QVERIFY(out.contains(QStringLiteral("▶ Write: main.py")));
        QVERIFY(out.contains(QStringLiteral("✗ Permission to use Bash has been denied.")));
        QVERIFY(f.states.contains(AgentState::Working));

        // What the CLI received.
        QFile file(record);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject rec = QJsonDocument::fromJson(file.readAll()).object();
        QVERIFY(rec.value(QStringLiteral("stdin"))
                    .toString()
                    .contains(QStringLiteral("Write the script")));
        QCOMPARE(QDir(rec.value(QStringLiteral("cwd")).toString()).canonicalPath(),
            QDir(f.project).canonicalPath());
        QVERIFY(!rec.value(QStringLiteral("hasApiKey")).toBool()); // subscription: key removed
        QVERIFY(rec.value(QStringLiteral("args"))
                    .toArray()
                    .contains(QStringLiteral("--append-system-prompt-file")));

        // Usage recorded as a subscription: no charge, tokens counted.
        const UsageTotals total = f.ledger.total();
        QCOMPARE(total.requests, 3);
        QCOMPARE(total.inputTokens, qint64(1500));
        QCOMPARE(total.outputTokens, qint64(450));
        QCOMPARE(total.costUsd, 0.0);
        QVERIFY(f.ledger.recent(1).first().note.contains(QStringLiteral("0.0123")));
    }

    void claudeCodeBlockedAndFailed()
    {
        Fixture f;
        ProviderConfig claude = *f.providers.provider(QStringLiteral("claude-code"));
        claude.baseUrl = QStringLiteral(FAKE_CLAUDE_PATH);
        f.providers.update(claude);
        Agent ada = *f.ws->agent(kAda);
        ada.provider = { QStringLiteral("claude-code"), QString() };
        QVERIFY(f.ws->updateAgent(ada));
        qunsetenv("FAKE_CLAUDE_RECORD");
        QSignalSpy ended(f.manager.get(), &RuntimeManager::runEnded);

        qputenv("FAKE_CLAUDE_MODE", "blocked");
        QVERIFY(f.manager->startTask(kWriteTask));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 30000);
        QCOMPARE(ended.last().at(2).value<RunOutcome>(), RunOutcome::Blocked);
        QCOMPARE(f.ws->task(kWriteTask)->resultSummary, QStringLiteral("pytest is not allowed"));

        qputenv("FAKE_CLAUDE_MODE", "noresult");
        QVERIFY(f.manager->startTask(kWriteTask));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 2, 30000);
        QCOMPARE(ended.last().at(2).value<RunOutcome>(), RunOutcome::Failed);
        QVERIFY2(ended.last().at(3).toString().contains(QStringLiteral("/login")),
            qPrintable(ended.last().at(3).toString()));
        qunsetenv("FAKE_CLAUDE_MODE");
    }

    void missingClaudeCodeIsReported()
    {
        QString program, error;
        QStringList wrapped;
        QVERIFY(!ClaudeCodeRun::resolveCommand(
            QStringLiteral("definitely-not-claude-xyz"), {}, &program, &wrapped, &error));
        QVERIFY(error.contains(QStringLiteral("not found")));
        QVERIFY(ClaudeCodeRun::resolveCommand(QStringLiteral(FAKE_CLAUDE_PATH),
            { QStringLiteral("-p") }, &program, &wrapped, &error));
        QCOMPARE(wrapped, QStringList({ QStringLiteral("-p") }));
    }
};

QTEST_GUILESS_MAIN(TestAgentRun)
#include "tst_agentrun.moc"
