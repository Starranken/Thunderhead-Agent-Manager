#include "core/model/ExampleWorkspace.h"
#include "core/model/Workspace.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/spending/SpendLedger.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace thunderhead::core;

namespace {

const QString kAda = QStringLiteral("example-ada");
const QString kScript = QStringLiteral("example-python-script");

// The example workspace with the script room's folder set to a real temp dir.
struct Fixture {
    QTemporaryDir root;
    QString project; // <root>/project
    QString outside; // <root>/outside
    std::unique_ptr<Workspace> ws = createExampleWorkspace(QStringLiteral("Perms"));
    SafetySwitch safety;
    SpendLedger ledger;

    Fixture()
    {
        project = QDir(root.path()).filePath(QStringLiteral("project"));
        outside = QDir(root.path()).filePath(QStringLiteral("outside"));
        QDir().mkpath(project + QStringLiteral("/src"));
        QDir().mkpath(outside);
        Room room = *ws->room(kScript);
        room.location = { LocationKind::Local, project };
        ws->updateRoom(room);
        ledger.open(QStringLiteral(":memory:"));
    }

    PermissionEnforcer enforcer() const { return PermissionEnforcer(*ws, &safety, &ledger); }

    Decision check(ActionRequest action) const
    {
        if (action.agentId.isEmpty())
            action.agentId = kAda;
        return enforcer().check(action);
    }

    void setPermissions(const std::function<void(PermissionProfile&)>& edit)
    {
        Agent a = *ws->agent(kAda);
        edit(a.permissions);
        QVERIFY(ws->updateAgent(a));
    }
};

ActionRequest file(ActionKind kind, const QString& path)
{
    ActionRequest a;
    a.kind = kind;
    a.path = path;
    return a;
}

ActionRequest command(const QString& program, const QString& dir = {})
{
    ActionRequest a;
    a.kind = ActionKind::RunCommand;
    a.program = program;
    a.workingDir = dir;
    return a;
}

ActionRequest git(const QString& action)
{
    ActionRequest a;
    a.kind = ActionKind::Git;
    a.gitAction = action;
    return a;
}

} // namespace

class TestPermissions : public QObject {
    Q_OBJECT
private slots:
    // ---------------------------------------------------------------- Paths

    void resolvesRelativeAndDotDot()
    {
        QTemporaryDir dir;
        const QString base = dir.path();
        const QString resolved
            = PermissionEnforcer::resolvePath(QStringLiteral("a/../b/c.txt"), base);
        QCOMPARE(resolved,
            QDir(PermissionEnforcer::resolvePath(base, {})).filePath(QStringLiteral("b/c.txt")));
        QVERIFY(PermissionEnforcer::resolvePath(QStringLiteral("relative"), {}).isEmpty());
        QVERIFY(PermissionEnforcer::resolvePath(QString(), base).isEmpty());
        QVERIFY(PermissionEnforcer::resolvePath(
            QStringLiteral("a") + QChar(0) + QStringLiteral("b"), base)
                    .isEmpty());
    }

    void insideIsNotJustAPrefix()
    {
        QVERIFY(PermissionEnforcer::isInside(
            QStringLiteral("/p/project"), QStringLiteral("/p/project")));
        QVERIFY(PermissionEnforcer::isInside(
            QStringLiteral("/p/project/a"), QStringLiteral("/p/project")));
        QVERIFY(!PermissionEnforcer::isInside(
            QStringLiteral("/p/project-other/a"), QStringLiteral("/p/project")));
        QVERIFY(!PermissionEnforcer::isInside(QStringLiteral("/p"), QStringLiteral("/p/project")));
        QVERIFY(!PermissionEnforcer::isInside(QString(), QStringLiteral("/p")));
    }

    // ---------------------------------------------------------------- Files

    void filesInsideTheProjectAreAllowed()
    {
        Fixture f;
        QVERIFY(f.check(file(ActionKind::ReadFile, f.project + QStringLiteral("/src/main.py")))
                    .allowed());
        QVERIFY(f.check(file(ActionKind::WriteFile, QStringLiteral("src/new.py")))
                    .allowed()); // relative
        QVERIFY(f.check(file(ActionKind::ListDir, f.project)).allowed());
        QVERIFY(f.check(file(ActionKind::DeleteFile, f.project + QStringLiteral("/src/old.py")))
                    .allowed());
    }

    void filesOutsideNeedApproval()
    {
        Fixture f;
        const Decision d
            = f.check(file(ActionKind::WriteFile, f.outside + QStringLiteral("/x.txt")));
        QCOMPARE(d.verdict, Verdict::NeedsApproval);
        QVERIFY(!d.reason.isEmpty());
        QCOMPARE(
            f.check(file(ActionKind::DeleteFile, f.outside + QStringLiteral("/x.txt"))).verdict,
            Verdict::NeedsApproval);
    }

    void dotDotCannotEscape()
    {
        Fixture f;
        QCOMPARE(
            f.check(file(ActionKind::ReadFile, f.project + QStringLiteral("/../outside/secret")))
                .verdict,
            Verdict::NeedsApproval);
        QCOMPARE(f.check(file(ActionKind::ReadFile, QStringLiteral("../outside/secret"))).verdict,
            Verdict::NeedsApproval);
        // A sibling whose name starts with the project's name is still outside.
        QDir().mkpath(f.project + QStringLiteral("-evil"));
        QCOMPARE(f.check(file(ActionKind::ReadFile, f.project + QStringLiteral("-evil/x"))).verdict,
            Verdict::NeedsApproval);
    }

    void symlinksCannotEscape()
    {
        Fixture f;
        const QString link = f.project + QStringLiteral("/escape");
#ifdef Q_OS_WIN
        // QFile::link makes a shortcut (.lnk) on Windows, which the file
        // system does not follow. A directory junction is the real escape
        // route, and it needs no admin rights.
        const int rc = QProcess::execute(QStringLiteral("cmd"),
            { QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"),
                QDir::toNativeSeparators(link), QDir::toNativeSeparators(f.outside) });
        if (rc != 0 || !QFileInfo(link).isDir())
            QSKIP("Could not create a directory junction here.");
#else
        if (!QFile::link(f.outside, link))
            QSKIP("This system cannot create symbolic links here.");
#endif
        QCOMPARE(f.check(file(ActionKind::ReadFile, link + QStringLiteral("/secret"))).verdict,
            Verdict::NeedsApproval);
        QCOMPARE(f.check(file(ActionKind::WriteFile, link + QStringLiteral("/new/file"))).verdict,
            Verdict::NeedsApproval);
    }

    void allowedPathsExtendTheRoots()
    {
        Fixture f;
        f.setPermissions([&](PermissionProfile& p) { p.allowedPaths = { f.outside }; });
        QVERIFY(
            f.check(file(ActionKind::WriteFile, f.outside + QStringLiteral("/x.txt"))).allowed());
    }

    void agentWithoutAFolderMustAsk()
    {
        auto ws = createExampleWorkspace(QStringLiteral("No folder")); // location not set
        PermissionEnforcer enforcer(*ws);
        ActionRequest a = file(ActionKind::ReadFile, QDir::tempPath() + QStringLiteral("/x"));
        a.agentId = kAda;
        QCOMPARE(enforcer.check(a).verdict, Verdict::NeedsApproval);
    }

    // ---------------------------------------------------------------- Commands

    void commandsOnTheListRunInsideTheProject()
    {
        Fixture f;
        QCOMPARE(f.check(command(QStringLiteral("pytest"))).verdict, Verdict::NeedsApproval);
        f.setPermissions(
            [](PermissionProfile& p) { p.allowedCommands = { QStringLiteral("pytest") }; });
        QVERIFY(f.check(command(QStringLiteral("pytest"))).allowed());
        QVERIFY(f.check(command(QStringLiteral("pytest"), f.project + QStringLiteral("/src")))
                    .allowed());
        // Same program, but outside the project.
        QCOMPARE(
            f.check(command(QStringLiteral("pytest"), f.outside)).verdict, Verdict::NeedsApproval);
        // A path that merely ends in an allowed name is not that program.
        QCOMPARE(f.check(command(f.outside + QStringLiteral("/pytest"))).verdict,
            Verdict::NeedsApproval);
        QCOMPARE(f.check(command(QStringLiteral("./pytest"))).verdict, Verdict::NeedsApproval);
        QCOMPARE(f.check(command(QStringLiteral("python"))).verdict, Verdict::NeedsApproval);
    }

    // ---------------------------------------------------------------- Git

    void gitRules()
    {
        Fixture f; // the example gives status, diff and log
        QVERIFY(f.check(git(QStringLiteral("status"))).allowed());
        QCOMPARE(f.check(git(QStringLiteral("commit"))).verdict, Verdict::NeedsApproval);
        QCOMPARE(f.check(git(QStringLiteral("rebase-everything"))).verdict, Verdict::Deny);

        f.setPermissions([](PermissionProfile& p) {
            p.gitActions = PermissionProfile::knownGitActions(); // everything, including push
        });
        QVERIFY(f.check(git(QStringLiteral("commit"))).allowed());
        // Push writes to another machine: always asked, whatever the profile says.
        QCOMPARE(f.check(git(QStringLiteral("push"))).verdict, Verdict::NeedsApproval);
    }

    // ---------------------------------------------------------------- Network

    void networkHosts()
    {
        Fixture f;
        ActionRequest a;
        a.kind = ActionKind::Network;
        a.host = QStringLiteral("files.pypi.org");
        QCOMPARE(f.check(a).verdict, Verdict::NeedsApproval);
        f.setPermissions(
            [](PermissionProfile& p) { p.allowedHosts = { QStringLiteral("pypi.org") }; });
        QVERIFY(f.check(a).allowed()); // subdomain
        a.host = QStringLiteral("evilpypi.org");
        QCOMPARE(f.check(a).verdict, Verdict::NeedsApproval); // not a subdomain
        a.host = QString();
        QCOMPARE(f.check(a).verdict, Verdict::Deny);
    }

    // ---------------------------------------------------------------- Spending

    void spendingFollowsTheDailyLimit()
    {
        Fixture f;
        ActionRequest a;
        a.kind = ActionKind::Spend;
        a.costUsd = 0.10;
        QCOMPARE(f.check(a).verdict, Verdict::NeedsApproval); // default limit is $0

        f.setPermissions([](PermissionProfile& p) { p.spendLimitUsd = 1.0; });
        QVERIFY(f.check(a).allowed());

        UsageRecord spent;
        spent.providerId = QStringLiteral("anthropic");
        spent.agentId = kAda;
        spent.costUsd = 0.95;
        QVERIFY(f.ledger.record(spent));
        QCOMPARE(f.check(a).verdict, Verdict::NeedsApproval); // 0.95 + 0.10 > 1.00

        // Yesterday's spending does not count today.
        UsageRecord old = spent;
        old.at = SpendLedger::startOfTodayUtc().addSecs(-60);
        old.costUsd = 100.0;
        QVERIFY(f.ledger.record(old));
        a.costUsd = 0.05;
        QVERIFY(f.check(a).allowed()); // 0.95 + 0.05 <= 1.00

        a.costUsd = 0.0;
        QVERIFY(f.check(a).allowed());
        a.costUsd = -1.0;
        QCOMPARE(f.check(a).verdict, Verdict::Deny);
    }

    // ---------------------------------------------------------------- Always asked

    void someActionsAlwaysNeedApproval()
    {
        Fixture f;
        f.setPermissions([](PermissionProfile& p) {
            p.allowedCommands = { QStringLiteral("anything") };
            p.allowedHosts = { QStringLiteral("example.com") };
            p.spendLimitUsd = 1000;
        });
        for (ActionKind kind : { ActionKind::CreateTeam, ActionKind::ExternalMessage }) {
            ActionRequest a;
            a.kind = kind;
            QCOMPARE(f.check(a).verdict, Verdict::NeedsApproval);
            a.agentId = Workspace::thunderheadRoomId();
            QCOMPARE(f.enforcer().check(a).verdict, Verdict::NeedsApproval);
        }
    }

    void thunderheadDoesNotActDirectly()
    {
        Fixture f;
        ActionRequest a = file(ActionKind::ReadFile, f.project + QStringLiteral("/x"));
        a.agentId = Workspace::thunderheadRoomId();
        QCOMPARE(f.enforcer().check(a).verdict, Verdict::Deny);
        ActionRequest spend;
        spend.kind = ActionKind::Spend;
        spend.agentId = Workspace::thunderheadRoomId();
        QVERIFY(f.enforcer().check(spend).allowed()); // free (subscription) calls
        spend.costUsd = 0.5;
        QCOMPARE(f.enforcer().check(spend).verdict, Verdict::NeedsApproval);
    }

    void unknownAgentsAreDenied()
    {
        Fixture f;
        ActionRequest a = file(ActionKind::ReadFile, f.project);
        a.agentId = QStringLiteral("ghost");
        QCOMPARE(f.enforcer().check(a).verdict, Verdict::Deny);
    }

    void pauseDeniesEverything()
    {
        Fixture f;
        f.setPermissions(
            [](PermissionProfile& p) { p.allowedCommands = { QStringLiteral("pytest") }; });
        f.safety.setPaused(true);
        QCOMPARE(f.check(command(QStringLiteral("pytest"))).verdict, Verdict::Deny);
        QCOMPARE(f.check(file(ActionKind::ReadFile, f.project)).verdict, Verdict::Deny);
        f.safety.setPaused(false);
        QVERIFY(f.check(command(QStringLiteral("pytest"))).allowed());
    }

    // ---------------------------------------------------------------- Profiles

    void widenningAProfileNeedsApproval()
    {
        Fixture f;
        PermissionEnforcer e = f.enforcer();
        PermissionProfile p = f.ws->agent(kAda)->permissions;

        PermissionProfile narrower = p;
        narrower.gitActions.removeAll(QStringLiteral("log"));
        QVERIFY(e.checkProfileChange(kAda, narrower).allowed());

        PermissionProfile inProject = p;
        inProject.allowedPaths << f.project + QStringLiteral("/src");
        QVERIFY(e.checkProfileChange(kAda, inProject).allowed());

        for (auto widen : std::initializer_list<std::function<void(PermissionProfile&)>> {
                 [&](PermissionProfile& q) { q.allowedPaths << f.outside; },
                 [](PermissionProfile& q) { q.allowedCommands << QStringLiteral("rm"); },
                 [](PermissionProfile& q) { q.allowedHosts << QStringLiteral("example.com"); },
                 [](PermissionProfile& q) { q.gitActions << QStringLiteral("push"); },
                 [](PermissionProfile& q) { q.spendLimitUsd = 5; } }) {
            PermissionProfile wider = p;
            widen(wider);
            const Decision d = e.checkProfileChange(kAda, wider);
            QCOMPARE(d.verdict, Verdict::NeedsApproval);
            QVERIFY(d.reason.contains(QStringLiteral("Ada")));
        }
    }

    void grantingRemembersOnlySafeThings()
    {
        Fixture f;
        PermissionProfile p;
        QVERIFY(PermissionEnforcer::grant(p, command(QStringLiteral("pytest"))));
        QCOMPARE(p.allowedCommands, QStringList({ QStringLiteral("pytest") }));
        QVERIFY(PermissionEnforcer::grant(p, git(QStringLiteral("commit"))));
        QVERIFY(!PermissionEnforcer::grant(p, git(QStringLiteral("push"))));
        QVERIFY(!p.gitActions.contains(QStringLiteral("push")));
        QVERIFY(PermissionEnforcer::grant(
            p, file(ActionKind::WriteFile, f.outside + QStringLiteral("/x.txt"))));
        QCOMPARE(p.allowedPaths, QStringList({ PermissionEnforcer::resolvePath(f.outside, {}) }));

        ActionRequest spend;
        spend.kind = ActionKind::Spend;
        QVERIFY(!PermissionEnforcer::grant(p, spend));
        ActionRequest team;
        team.kind = ActionKind::CreateTeam;
        QVERIFY(!PermissionEnforcer::grant(p, team));
        QVERIFY(!PermissionEnforcer::grant(p, file(ActionKind::DeleteFile, f.outside)));

        // And a granted action is then allowed.
        f.setPermissions([&](PermissionProfile& q) { q = p; });
        QVERIFY(
            f.check(file(ActionKind::WriteFile, f.outside + QStringLiteral("/y.txt"))).allowed());
    }
};

QTEST_GUILESS_MAIN(TestPermissions)
#include "tst_permissions.moc"
