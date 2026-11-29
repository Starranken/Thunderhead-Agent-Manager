#include "core/model/ExampleWorkspace.h"
#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/tools/ToolRuntime.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <optional>

using namespace thunderhead::core;

namespace {

const QString kAda = QStringLiteral("example-ada");
const QString kScript = QStringLiteral("example-python-script");

struct Fixture {
    QTemporaryDir root;
    QString project;
    QString outside;
    std::unique_ptr<Workspace> ws = createExampleWorkspace(QStringLiteral("Tools"));
    ActivityMonitor monitor;
    ApprovalQueue approvals;
    SafetySwitch safety;
    std::unique_ptr<ToolRuntime> tools;

    Fixture()
    {
        project = QDir(root.path()).filePath(QStringLiteral("project"));
        outside = QDir(root.path()).filePath(QStringLiteral("outside"));
        QDir().mkpath(project);
        QDir().mkpath(outside);
        Room room = *ws->room(kScript);
        room.location = { LocationKind::Local, project };
        ws->updateRoom(room);
        tools = std::make_unique<ToolRuntime>(*ws, &monitor, &approvals, &safety, nullptr);
    }

    ToolContext context() const { return { kAda, kScript, QStringLiteral("t"), project }; }

    void setPermissions(const std::function<void(PermissionProfile&)>& edit)
    {
        Agent a = *ws->agent(kAda);
        edit(a.permissions);
        ws->updateAgent(a);
    }

    // Starts a call; the outcome arrives later (or at once).
    std::shared_ptr<std::optional<ToolOutcome>> start(const QString& name, const QJsonObject& args)
    {
        auto result = std::make_shared<std::optional<ToolOutcome>>();
        ToolCall call { QStringLiteral("id"), name,
            QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)) };
        tools->run(context(), call, [result](const ToolOutcome& o) { *result = o; });
        return result;
    }

    ToolOutcome run(const QString& name, const QJsonObject& args)
    {
        auto result = start(name, args);
        if (!QTest::qWaitFor([&] { return result->has_value(); }, 30000)) {
            ToolOutcome timedOut;
            timedOut.ok = false;
            timedOut.output = QStringLiteral("timed out");
            return timedOut;
        }
        return result->value();
    }

    QString read(const QString& relative) const
    {
        QFile f(QDir(project).filePath(relative));
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    }
};

bool gitAvailable()
{
    QProcess p;
    p.start(QStringLiteral("git"), { QStringLiteral("--version") });
    return p.waitForFinished(10000) && p.exitCode() == 0;
}

} // namespace

class TestToolRuntime : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        // A commit needs an identity; supply one without touching git config.
        qputenv("GIT_AUTHOR_NAME", "Test");
        qputenv("GIT_AUTHOR_EMAIL", "test@example.invalid");
        qputenv("GIT_COMMITTER_NAME", "Test");
        qputenv("GIT_COMMITTER_EMAIL", "test@example.invalid");
    }

    void specsIncludeRoleToolsAndTaskTools()
    {
        const QList<ToolSpec> coder = ToolRuntime::specsFor(
            { QStringLiteral("read_file"), QStringLiteral("write_file"), QStringLiteral("git") });
        QStringList names;
        for (const ToolSpec& s : coder)
            names << s.name;
        QCOMPARE(names,
            QStringList(
                { QStringLiteral("read_file"), QStringLiteral("write_file"), QStringLiteral("git"),
                    QStringLiteral("complete_task"), QStringLiteral("block_task") }));
        for (const ToolSpec& s : coder)
            QCOMPARE(
                s.parameters.value(QStringLiteral("type")).toString(), QStringLiteral("object"));
    }

    void filesInsideTheProject()
    {
        Fixture f;
        ToolOutcome o = f.run(QStringLiteral("write_file"),
            { { QStringLiteral("path"), QStringLiteral("src/main.py") },
                { QStringLiteral("content"), QStringLiteral("print(1)\n") } });
        QVERIFY2(o.ok, qPrintable(o.output));
        QCOMPARE(f.read(QStringLiteral("src/main.py")), QStringLiteral("print(1)\n"));

        o = f.run(QStringLiteral("read_file"),
            { { QStringLiteral("path"), QStringLiteral("src/main.py") } });
        QVERIFY(o.ok);
        QCOMPARE(o.output, QStringLiteral("print(1)\n"));

        o = f.run(QStringLiteral("list_dir"), { { QStringLiteral("path"), QStringLiteral(".") } });
        QVERIFY(o.ok);
        QVERIFY(o.output.contains(QStringLiteral("src/")));
        QVERIFY(f.approvals.pending().isEmpty());
    }

    void outsideTheProjectWaitsForApproval()
    {
        Fixture f;
        const QString target = QDir(f.outside).filePath(QStringLiteral("note.txt"));
        auto result = f.start(QStringLiteral("write_file"),
            { { QStringLiteral("path"), target },
                { QStringLiteral("content"), QStringLiteral("x") } });
        QVERIFY(!result->has_value()); // waiting
        QCOMPARE(f.approvals.pendingCount(), 1);
        QCOMPARE(f.monitor.activity(kAda).state, AgentState::WaitingApproval);
        QVERIFY(!QFile::exists(target));

        QVERIFY(f.approvals.approve(f.approvals.pending().first().id));
        QVERIFY(result->has_value());
        QVERIFY2(result->value().ok, qPrintable(result->value().output));
        QVERIFY(QFile::exists(target));
        QCOMPARE(f.monitor.activity(kAda).state, AgentState::Working);
    }

    void deniedApprovalIsReported()
    {
        Fixture f;
        auto result = f.start(QStringLiteral("run_command"),
            { { QStringLiteral("program"), QStringLiteral("rm") },
                { QStringLiteral("args"),
                    QJsonArray { QStringLiteral("-rf"), QStringLiteral("/") } } });
        QCOMPARE(f.approvals.pendingCount(), 1);
        QVERIFY(f.approvals.deny(f.approvals.pending().first().id, QStringLiteral("no way")));
        QVERIFY(result->has_value());
        QVERIFY(!result->value().ok);
        QVERIFY2(result->value().output.contains(QStringLiteral("no way")),
            qPrintable(result->value().output));
    }

    void writingIntoGitIsRefused()
    {
        Fixture f;
        const ToolOutcome o = f.run(QStringLiteral("write_file"),
            { { QStringLiteral("path"), QStringLiteral(".git/hooks/post-commit") },
                { QStringLiteral("content"), QStringLiteral("evil") } });
        QVERIFY(!o.ok);
        QVERIFY(o.output.contains(QStringLiteral(".git")));
        QVERIFY(!QFile::exists(QDir(f.project).filePath(QStringLiteral(".git/hooks/post-commit"))));
        QVERIFY(ToolRuntime::isInsideGitFolder(QStringLiteral("/p/.git/config")));
        QVERIFY(ToolRuntime::isInsideGitFolder(QStringLiteral("C:/p/.GIT/x")));
        QVERIFY(!ToolRuntime::isInsideGitFolder(QStringLiteral("/p/.github/workflows/ci.yml")));
    }

    void allowedCommandsRun()
    {
        if (!gitAvailable())
            QSKIP("git is not installed");
        Fixture f;
        f.setPermissions(
            [](PermissionProfile& p) { p.allowedCommands = { QStringLiteral("git") }; });
        const ToolOutcome o = f.run(QStringLiteral("run_command"),
            { { QStringLiteral("program"), QStringLiteral("git") },
                { QStringLiteral("args"), QJsonArray { QStringLiteral("--version") } } });
        QVERIFY2(o.ok, qPrintable(o.output));
        QVERIFY(o.output.startsWith(QStringLiteral("Exit code 0")));
        QVERIFY(o.output.contains(QStringLiteral("git version")));
    }

    void missingProgramsAreReported()
    {
        Fixture f;
        f.setPermissions([](PermissionProfile& p) {
            p.allowedCommands = { QStringLiteral("no-such-program-xyz") };
        });
        const ToolOutcome o = f.run(QStringLiteral("run_command"),
            { { QStringLiteral("program"), QStringLiteral("no-such-program-xyz") },
                { QStringLiteral("args"), QJsonArray() } });
        QVERIFY(!o.ok);
        QVERIFY2(o.output.contains(QStringLiteral("not installed")), qPrintable(o.output));
    }

    void gitHooksDoNotRun()
    {
        if (!gitAvailable())
            QSKIP("git is not installed");
        Fixture f;
        f.setPermissions([](PermissionProfile& p) {
            p.gitActions
                = { QStringLiteral("status"), QStringLiteral("add"), QStringLiteral("commit") };
        });
        QCOMPARE(QProcess::execute(QStringLiteral("git"),
                     { QStringLiteral("init"), QStringLiteral("-q"), f.project }),
            0);
        // A hook planted in the repository (e.g. by an earlier, approved command).
        const QString marker = QDir(f.root.path()).filePath(QStringLiteral("hook-ran"));
        const QString hook = QDir(f.project).filePath(QStringLiteral(".git/hooks/pre-commit"));
        QFile hookFile(hook);
        QVERIFY(hookFile.open(QIODevice::WriteOnly));
        hookFile.write(QStringLiteral("#!/bin/sh\necho ran > '%1'\n").arg(marker).toUtf8());
        hookFile.close();
        hookFile.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

        QVERIFY(f.run(QStringLiteral("write_file"),
                     { { QStringLiteral("path"), QStringLiteral("a.txt") },
                         { QStringLiteral("content"), QStringLiteral("a") } })
                    .ok);
        ToolOutcome o = f.run(QStringLiteral("git"),
            { { QStringLiteral("action"), QStringLiteral("add") },
                { QStringLiteral("args"), QJsonArray { QStringLiteral("a.txt") } } });
        QVERIFY2(o.ok, qPrintable(o.output));
        o = f.run(QStringLiteral("git"),
            { { QStringLiteral("action"), QStringLiteral("commit") },
                { QStringLiteral("args"),
                    QJsonArray { QStringLiteral("-m"), QStringLiteral("first") } } });
        QVERIFY2(o.ok, qPrintable(o.output));
        QVERIFY2(!QFile::exists(marker), "the pre-commit hook ran");

        o = f.run(QStringLiteral("git"),
            { { QStringLiteral("action"), QStringLiteral("status") },
                { QStringLiteral("args"), QJsonArray() } });
        QVERIFY(o.ok);
    }

    void dangerousGitOptionsAreRefused()
    {
        QVERIFY(ToolRuntime::checkGitArguments({ QStringLiteral("-m"), QStringLiteral("msg") })
                    .isEmpty());
        QVERIFY(ToolRuntime::checkGitArguments({ QStringLiteral("--stat") }).isEmpty());
        for (const char* bad : { "-c", "-C", "--git-dir=/x", "--exec-path=/x",
                 "--output=/etc/passwd", "--ext-diff", "--upload-pack=evil", "--config-env=x" })
            QVERIFY2(!ToolRuntime::checkGitArguments({ QString::fromLatin1(bad) }).isEmpty(), bad);

        Fixture f;
        f.setPermissions([](PermissionProfile& p) { p.gitActions = { QStringLiteral("diff") }; });
        const ToolOutcome o = f.run(QStringLiteral("git"),
            { { QStringLiteral("action"), QStringLiteral("diff") },
                { QStringLiteral("args"), QJsonArray { QStringLiteral("--output=/tmp/x") } } });
        QVERIFY(!o.ok);
    }

    void taskToolsEndTheTask()
    {
        Fixture f;
        ToolOutcome o = f.run(QStringLiteral("complete_task"),
            { { QStringLiteral("summary"), QStringLiteral("Wrote main.py") } });
        QVERIFY(o.endsTask);
        QVERIFY(o.taskCompleted);
        QCOMPARE(o.summary, QStringLiteral("Wrote main.py"));
        o = f.run(QStringLiteral("block_task"),
            { { QStringLiteral("reason"), QStringLiteral("Need a spec") } });
        QVERIFY(o.endsTask);
        QVERIFY(!o.taskCompleted);
        QCOMPARE(o.summary, QStringLiteral("Need a spec"));
    }

    void badCallsFailCleanly()
    {
        Fixture f;
        ToolOutcome result;
        bool got = false;
        f.tools->run(f.context(),
            ToolCall {
                QStringLiteral("1"), QStringLiteral("read_file"), QStringLiteral("{not json") },
            [&](const ToolOutcome& o) {
                result = o;
                got = true;
            });
        QVERIFY(got);
        QVERIFY(!result.ok);
        QVERIFY(!f.run(QStringLiteral("no_such_tool"), {}).ok);
        QVERIFY(!f.run(QStringLiteral("read_file"), {}).ok); // missing path
    }

    void stoppingCancelsWaitingCalls()
    {
        Fixture f;
        auto result = f.start(QStringLiteral("run_command"),
            { { QStringLiteral("program"), QStringLiteral("curl") },
                { QStringLiteral("args"), QJsonArray() } });
        QCOMPARE(f.approvals.pendingCount(), 1);
        const QString approvalId = f.approvals.pending().first().id;
        f.tools->cancelAgent(kAda);
        QVERIFY(result->has_value());
        QCOMPARE(result->value().output, QStringLiteral("Stopped."));
        QCOMPARE(f.approvals.pendingCount(), 0);
        QCOMPARE(f.approvals.request(approvalId)->status, ApprovalRequest::Status::Cancelled);
    }

    void pausedMeansDenied()
    {
        Fixture f;
        f.safety.setPaused(true);
        const ToolOutcome o = f.run(
            QStringLiteral("read_file"), { { QStringLiteral("path"), QStringLiteral("x") } });
        QVERIFY(!o.ok);
        QVERIFY(o.output.contains(QStringLiteral("paused")));
    }
};

QTEST_GUILESS_MAIN(TestToolRuntime)
#include "tst_toolruntime.moc"
