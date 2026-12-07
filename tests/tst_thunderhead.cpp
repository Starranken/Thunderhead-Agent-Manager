// The Thunderhead end to end, as the app wires it: you write in the chat;
// a stand-in for Claude Code (tests/support/fake_claude.cpp) plays the
// Thunderhead, calling the real MCP server's tools; an agent on a scripted
// local model does the task; the Thunderhead is woken when it finishes and
// reports back; approvals appear as cards in the chat.

#include "core/model/Workspace.h"
#include "core/persistence/WorkspaceStore.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/RuntimeManager.h"
#include "core/safety/ApprovalQueue.h"
#include "core/spending/SpendLedger.h"
#include "core/thunderhead/Thunderhead.h"
#include "core/thunderhead/ThunderheadSession.h"
#include "gui/MainWindow.h"
#include "gui/panels/ThunderheadChat.h"
#include "support/FakeChatServer.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace thunderhead;

namespace {

const QString kScript = QStringLiteral("example-python-script");
const QString kAda = QStringLiteral("example-ada");

QJsonObject toolCall(const QString& tool, const QJsonObject& args, const QString& save = {})
{
    QJsonObject call { { QStringLiteral("tool"), tool }, { QStringLiteral("args"), args } };
    if (!save.isEmpty())
        call.insert(QStringLiteral("save"), save);
    return call;
}

QString writeScript(const QString& dir, const QString& name, const QJsonArray& turns)
{
    const QString path = QDir(dir).filePath(name);
    QFile file(path);
    file.open(QIODevice::WriteOnly);
    file.write(QJsonDocument(QJsonObject { { QStringLiteral("turns"), turns } }).toJson());
    return path;
}

QList<QJsonObject> recordedTurns(const QString& path)
{
    QList<QJsonObject> turns;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return turns;
    for (const QByteArray& line : file.readAll().split('\n')) {
        if (!line.trimmed().isEmpty())
            turns << QJsonDocument::fromJson(line).object();
    }
    return turns;
}

bool chatHas(core::Thunderhead* th, core::ChatEntry::Kind kind, const QString& text)
{
    for (const core::ChatEntry& e : th->chat()->entries()) {
        if (e.kind == kind && e.text.contains(text))
            return true;
    }
    return false;
}

} // namespace

class TestThunderhead : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(m_settingsDir.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("ThunderheadTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_thunderhead"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    }

    void cleanup()
    {
        for (const char* name : { "FAKE_CLAUDE_SCRIPT", "FAKE_CLAUDE_RECORD", "FAKE_CLAUDE_MODE",
                 "FAKE_CLAUDE_NO_RESUME" })
            qunsetenv(name);
    }

    void chatRequestToFinishedTask()
    {
        QTemporaryDir dir, project, scratch;
        FakeChatServer model; // Ada's local model
        model.enqueue(FakeChatServer::toolCall(QStringLiteral("c1"), QStringLiteral("write_file"),
            { { QStringLiteral("path"), QStringLiteral("cli.py") },
                { QStringLiteral("content"), QStringLiteral("print('hi')\n") } }));
        model.enqueue(
            FakeChatServer::toolCall(QStringLiteral("c2"), QStringLiteral("complete_task"),
                { { QStringLiteral("summary"), QStringLiteral("Wrote cli.py") } }));

        const QString record = QDir(scratch.path()).filePath(QStringLiteral("turns.jsonl"));
        qputenv("FAKE_CLAUDE_RECORD", record.toUtf8());
        qputenv("FAKE_CLAUDE_SCRIPT",
            writeScript(scratch.path(), QStringLiteral("script.json"),
                {
                    QJsonObject {
                        { QStringLiteral("calls"),
                            QJsonArray {
                                toolCall(QStringLiteral("list_workspace"), {}),
                                toolCall(QStringLiteral("create_task"),
                                    { { QStringLiteral("room"), kScript },
                                        { QStringLiteral("title"), QStringLiteral("Write cli.py") },
                                        { QStringLiteral("description"),
                                            QStringLiteral("A script that prints hi.") } },
                                    QStringLiteral("task")),
                                toolCall(QStringLiteral("assign_task"),
                                    { { QStringLiteral("task"), QStringLiteral("$task") },
                                        { QStringLiteral("agent"), kAda } }),
                            } },
                        { QStringLiteral("text"), QStringLiteral("Ada is writing cli.py.") } },
                    QJsonObject { { QStringLiteral("calls"),
                                      QJsonArray { toolCall(QStringLiteral("report_to_user"),
                                          { { QStringLiteral("text"),
                                              QStringLiteral("cli.py is ready.") } }) } },
                        { QStringLiteral("text"), QStringLiteral("Done: Ada wrote cli.py.") } },
                    QJsonObject { { QStringLiteral("calls"),
                                      QJsonArray { toolCall(QStringLiteral("create_team"),
                                          { { QStringLiteral("name"), QStringLiteral("Docs") },
                                              { QStringLiteral("goal"),
                                                  QStringLiteral("Write the docs") } }) } },
                        { QStringLiteral("text"), QStringLiteral("Created the Docs team.") } },
                })
                .toUtf8());

        gui::MainWindow w;
        QVERIFY(w.createWorkspace(QStringLiteral("E2E"), dir.path(), true, nullptr));
        core::ProviderConfig ollama = *w.providerRegistry()->provider(QStringLiteral("ollama"));
        ollama.baseUrl = model.baseUrl();
        QVERIFY(w.providerRegistry()->update(ollama));
        core::ProviderConfig claude
            = *w.providerRegistry()->provider(QStringLiteral("claude-code"));
        claude.baseUrl = QStringLiteral(FAKE_CLAUDE_PATH);
        QVERIFY(w.providerRegistry()->update(claude));
        core::Room room = *w.workspace()->room(kScript);
        room.location = { core::LocationKind::Local, project.path() };
        QVERIFY(w.workspace()->updateRoom(room));
        core::Thunderhead* th = w.thunderhead();
        QVERIFY(th);
        th->session()->setBatchDelay(50);
        QCOMPARE(th->model(), QStringLiteral("opus"));

        // You write; the Thunderhead plans, creates the task and assigns Ada.
        gui::ThunderheadChat* chat = w.chatPanel();
        chat->input()->setPlainText(QStringLiteral("Please write a small CLI that prints hi."));
        chat->send();
        QVERIFY(chat->input()->toPlainText().isEmpty());
        QVERIFY(chatHas(th, core::ChatEntry::Kind::User, QStringLiteral("prints hi")));

        // Ada does the work; the Thunderhead is woken and reports back.
        QTRY_VERIFY_WITH_TIMEOUT(chatHas(th, core::ChatEntry::Kind::Thunderhead,
                                     QStringLiteral("Done: Ada wrote cli.py.")),
            30000);
        QVERIFY(QFile::exists(QDir(project.path()).filePath(QStringLiteral("cli.py"))));
        const core::Task* task = nullptr;
        for (const core::Task& t : w.workspace()->tasks()) {
            if (t.title == QLatin1String("Write cli.py"))
                task = w.workspace()->task(t.id);
        }
        QVERIFY(task);
        QCOMPARE(task->status, core::TaskStatus::Done);
        QVERIFY(chatHas(th, core::ChatEntry::Kind::Thunderhead, QStringLiteral("Ada is writing")));
        QVERIFY(
            chatHas(th, core::ChatEntry::Kind::Tool, QStringLiteral("create_task · Write cli.py")));
        QVERIFY(chatHas(th, core::ChatEntry::Kind::Notice, QStringLiteral("cli.py is ready.")));
        QVERIFY(
            chatHas(th, core::ChatEntry::Kind::Event, QStringLiteral("Ada completed the task")));
        QTRY_COMPARE(th->session()->status(), core::ThunderheadSession::Status::Ready);
        QVERIFY(chat->entryCount() >= 6);
        QVERIFY(chat->statusText().contains(QStringLiteral("Ready")));

        // What the Thunderhead was sent: your message, then the event.
        const QList<QJsonObject> turns = recordedTurns(record);
        QCOMPARE(turns.size(), 2);
        // The first turn of a session opens with the local model servers' state.
        const QString first = turns.at(0).value(QStringLiteral("turn")).toString();
        QVERIFY2(first.startsWith(QStringLiteral("[Events since your last turn]\n- Local model "
                                                 "servers checked: Ollama: up")),
            qPrintable(first));
        QVERIFY(first.endsWith(
            QStringLiteral("[The user says]\nPlease write a small CLI that prints hi.")));
        QVERIFY(turns.at(1)
                    .value(QStringLiteral("turn"))
                    .toString()
                    .contains(QStringLiteral("[Events since your last turn]")));
        QVERIFY(turns.at(1)
                    .value(QStringLiteral("turn"))
                    .toString()
                    .contains(QStringLiteral("Wrote cli.py")));
        // Launched as designed, from its own folder in the workspace.
        const QStringList args = [&] {
            QStringList list;
            for (const QJsonValue& v : turns.at(0).value(QStringLiteral("args")).toArray())
                list << v.toString();
            return list;
        }();
        QVERIFY(args.contains(QStringLiteral("--permission-mode")));
        QVERIFY(args.contains(QStringLiteral("dontAsk")));
        QVERIFY(args.contains(QStringLiteral("--session-id")));
        const QString sessionId = args.at(args.indexOf(QStringLiteral("--session-id")) + 1);
        QCOMPARE(sessionId, th->session()->sessionId());
        QCOMPARE(QDir(turns.at(0).value(QStringLiteral("cwd")).toString()).canonicalPath(),
            QDir(core::Thunderhead::workDirFor(dir.path())).canonicalPath());
        QVERIFY(QFile::exists(QDir(core::Thunderhead::workDirFor(dir.path()))
                                  .filePath(QStringLiteral("charter.md"))));

        // The memory has the finished task; the Thunderhead's usage is in the ledger.
        QVERIFY(core::WorkspaceStore::readMemory(dir.path(), kScript)
                    .contains(QStringLiteral("Write cli.py")));
        bool thunderheadUsage = false;
        for (const core::UsageTotals& t : w.spendLedger()->byAgent())
            thunderheadUsage = thunderheadUsage || t.key == core::Workspace::thunderheadRoomId();
        QVERIFY(thunderheadUsage);

        // A new team needs your approval: a card in the chat.
        chat->input()->setPlainText(QStringLiteral("Start a docs team."));
        chat->send();
        QPushButton* approve = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (approve = chat->findChild<QPushButton*>(QStringLiteral("approvals.approve")))
                != nullptr,
            10000);
        QCOMPARE(w.approvalQueue()->pendingCount(), 1);
        QTRY_VERIFY(approve->isVisible() || !chat->isVisible());
        approve->click();
        QTRY_VERIFY_WITH_TIMEOUT(chatHas(th, core::ChatEntry::Kind::Thunderhead,
                                     QStringLiteral("Created the Docs team.")),
            10000);
        bool docs = false;
        for (const core::Room& r : w.workspace()->rooms())
            docs = docs || r.name == QLatin1String("Docs");
        QVERIFY(docs);
        QCOMPARE(w.approvalQueue()->pendingCount(), 0);

        // Pausing stops it; the conversation is kept for next time.
        w.safetySwitch()->setPaused(true);
        QCOMPARE(th->session()->status(), core::ThunderheadSession::Status::Stopped);
        QVERIFY(chatHas(th, core::ChatEntry::Kind::Notice, QStringLiteral("Paused")));
        w.safetySwitch()->setPaused(false);

        // Reopened, it continues the same conversation (--resume).
        QVERIFY(w.saveWorkspace(nullptr));
        qputenv("FAKE_CLAUDE_SCRIPT",
            writeScript(scratch.path(), QStringLiteral("again.json"),
                { QJsonObject { { QStringLiteral("text"), QStringLiteral("Welcome back.") } } })
                .toUtf8());
        QVERIFY(w.openWorkspace(dir.path(), nullptr));
        th = w.thunderhead();
        th->session()->setBatchDelay(50);
        QCOMPARE(th->session()->sessionId(), sessionId);
        QVERIFY(chatHas(th, core::ChatEntry::Kind::Thunderhead, QStringLiteral("Done: Ada wrote")));
        chat->input()->setPlainText(QStringLiteral("Hello again"));
        chat->send();
        QTRY_VERIFY_WITH_TIMEOUT(
            chatHas(th, core::ChatEntry::Kind::Thunderhead, QStringLiteral("Welcome back.")),
            10000);
        QList<QJsonObject> all = recordedTurns(record);
        QStringList resumedArgs;
        for (const QJsonValue& v : all.last().value(QStringLiteral("args")).toArray())
            resumedArgs << v.toString();
        QCOMPARE(resumedArgs.at(resumedArgs.indexOf(QStringLiteral("--resume")) + 1), sessionId);

        // A conversation that cannot be resumed is replaced by a new one.
        qputenv("FAKE_CLAUDE_NO_RESUME", "1");
        th->session()->stop();
        chat->input()->setPlainText(QStringLiteral("Still there?"));
        chat->send();
        QTRY_VERIFY_WITH_TIMEOUT(
            chatHas(th, core::ChatEntry::Kind::Notice, QStringLiteral("could not be continued")),
            10000);
        QTRY_VERIFY_WITH_TIMEOUT(th->session()->status() == core::ThunderheadSession::Status::Ready
                && recordedTurns(record).size() == all.size() + 1,
            10000);
        all = recordedTurns(record);
        QVERIFY(all.last()
                    .value(QStringLiteral("turn"))
                    .toString()
                    .contains(QStringLiteral("Still there?")));
        QVERIFY(th->session()->sessionId() != sessionId);

        // A new conversation forgets the old one.
        chat->newConversation(false);
        QCOMPARE(th->chat()->entries().size(), 0);
        QCOMPARE(chat->entryCount(), 0);
        QVERIFY(th->session()->sessionId().isEmpty());
    }

    void claudeCodeAgentsAskThroughTheApp()
    {
        QTemporaryDir dir, project, scratch;
        const QString record = QDir(scratch.path()).filePath(QStringLiteral("worker.json"));
        qputenv("FAKE_CLAUDE_RECORD", record.toUtf8());
        qputenv("FAKE_CLAUDE_MODE", "permission");

        gui::MainWindow w;
        QVERIFY(w.createWorkspace(QStringLiteral("Workers"), dir.path(), true, nullptr));
        core::ProviderConfig claude
            = *w.providerRegistry()->provider(QStringLiteral("claude-code"));
        claude.baseUrl = QStringLiteral(FAKE_CLAUDE_PATH);
        QVERIFY(w.providerRegistry()->update(claude));
        core::Room room = *w.workspace()->room(kScript);
        room.location = { core::LocationKind::Local, project.path() };
        QVERIFY(w.workspace()->updateRoom(room));
        core::Agent ada = *w.workspace()->agent(kAda);
        ada.provider = { QStringLiteral("claude-code"), QString() };
        QVERIFY(w.workspace()->updateAgent(ada));

        // Running pytest is not on Ada's list: the app asks you.
        QSignalSpy ended(w.runtimeManager(), &core::RuntimeManager::runEnded);
        QString error;
        QVERIFY2(w.runtimeManager()->startTask(QStringLiteral("example-task-write"), &error),
            qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(w.approvalQueue()->pendingCount(), 1, 15000);
        const core::ApprovalRequest request = w.approvalQueue()->pending().first();
        QCOMPARE(request.action.agentId, kAda);
        QCOMPARE(request.action.program, QStringLiteral("pytest"));
        QVERIFY(w.approvalQueue()->approve(request.id, true)); // always allow
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 15000);
        QCOMPARE(ended.first().at(2).value<core::RunOutcome>(), core::RunOutcome::Completed);
        QCOMPARE(w.workspace()->task(QStringLiteral("example-task-write"))->resultSummary,
            QStringLiteral("Ran pytest -q."));
        // "Always allow" added it to Ada's permissions.
        QVERIFY(w.workspace()->agent(kAda)->permissions.allowedCommands.contains(
            QStringLiteral("pytest")));

        // It was started with the app's MCP server and its own token.
        QFile file(record);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject recorded = QJsonDocument::fromJson(file.readAll()).object();
        QStringList args;
        for (const QJsonValue& v : recorded.value(QStringLiteral("args")).toArray())
            args << v.toString();
        QCOMPARE(args.at(args.indexOf(QStringLiteral("--permission-prompt-tool")) + 1),
            QStringLiteral("mcp__thunderhead__approve"));
        QVERIFY(args.contains(QStringLiteral("--mcp-config")));
        QVERIFY(recorded.value(QStringLiteral("mcpConfigHasToken")).toBool());
        QVERIFY(args.at(args.indexOf(QStringLiteral("--allowedTools")) + 1)
                    .contains(QStringLiteral("mcp__thunderhead__ask_thunderhead")));
        // The token ended with the run: the MCP config file is gone.
        QVERIFY(!QFile::exists(args.at(args.indexOf(QStringLiteral("--mcp-config")) + 1)));
    }

private:
    QTemporaryDir m_settingsDir;
};

QTEST_MAIN(TestThunderhead)
#include "tst_thunderhead.moc"
