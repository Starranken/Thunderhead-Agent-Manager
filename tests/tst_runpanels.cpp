// The run machinery as the app wires it: a task run started through the
// main window, and the Providers dialog's connection test.

#include "core/model/Workspace.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/RuntimeManager.h"
#include "gui/dialogs/AgentDialog.h"
#include "gui/dialogs/ProviderSettingsDialog.h"
#include "gui/MainWindow.h"
#include "support/FakeChatServer.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>

using namespace thunderhead;

namespace {
const QString kAda = QStringLiteral("example-ada");
const QString kScript = QStringLiteral("example-python-script");
const QString kWriteTask = QStringLiteral("example-task-write");
} // namespace

class TestRunPanels : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(m_settingsDir.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("ThunderheadTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_runpanels"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    }

    void runningATaskFromTheWindow()
    {
        QTemporaryDir dir, project;
        FakeChatServer server;
        server.enqueue(FakeChatServer::toolCall(QStringLiteral("c1"), QStringLiteral("write_file"),
            { { QStringLiteral("path"), QStringLiteral("cli.py") },
                { QStringLiteral("content"), QStringLiteral("x = 1\n") } }));
        server.enqueue(
            FakeChatServer::toolCall(QStringLiteral("c2"), QStringLiteral("complete_task"),
                { { QStringLiteral("summary"), QStringLiteral("Added cli.py") } }));

        gui::MainWindow w;
        QVERIFY(w.createWorkspace(QStringLiteral("Runs"), dir.path(), true, nullptr));
        QVERIFY(w.runtimeManager());
        core::ProviderConfig ollama = *w.providerRegistry()->provider(QStringLiteral("ollama"));
        ollama.baseUrl = server.baseUrl();
        QVERIFY(w.providerRegistry()->update(ollama));
        core::Room room = *w.workspace()->room(kScript);
        room.location = { core::LocationKind::Local, project.path() };
        QVERIFY(w.workspace()->updateRoom(room));

        QSignalSpy ended(w.runtimeManager(), &core::RuntimeManager::runEnded);
        QString error;
        QVERIFY2(w.runtimeManager()->startTask(kWriteTask, &error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 30000);
        QCOMPARE(w.workspace()->task(kWriteTask)->status, core::TaskStatus::Done);
        QVERIFY(QFile::exists(QDir(project.path()).filePath(QStringLiteral("cli.py"))));
        QVERIFY2(w.statusBar()->currentMessage().contains(QStringLiteral("Ada completed a task")),
            qPrintable(w.statusBar()->currentMessage()));
        QCOMPARE(w.spendLedger()->total().requests, 2);

        // A new workspace gets a fresh runtime; the old one is gone.
        QTemporaryDir other;
        QPointer<core::RuntimeManager> old = w.runtimeManager();
        QVERIFY(w.createWorkspace(QStringLiteral("Other"), other.path(), false, nullptr));
        QVERIFY(!old);
        QVERIFY(w.runtimeManager());
    }

    void connectionTest()
    {
        QTemporaryDir dir;
        FakeChatServer server;
        server.setModels({ QStringLiteral("qwen2.5-coder:14b") });
        core::ProviderRegistry registry;
        core::ProviderConfig ollama = *registry.provider(QStringLiteral("ollama"));
        ollama.baseUrl = server.baseUrl();
        QVERIFY(registry.update(ollama));
        core::ProviderConfig claude = *registry.provider(QStringLiteral("claude-code"));
        claude.baseUrl = QStringLiteral(FAKE_CLAUDE_PATH);
        QVERIFY(registry.update(claude));
        gui::ProviderSettingsDialog dialog(
            &registry, nullptr, QDir(dir.path()).filePath(QStringLiteral("p.json")));

        bool ok = false;
        QString message = dialog.testConnection(QStringLiteral("ollama"), &ok);
        QVERIFY2(ok, qPrintable(message));
        QVERIFY(message.contains(QStringLiteral("qwen2.5-coder:14b")));

        // A server that is not running.
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
        ollama.baseUrl = QStringLiteral("http://127.0.0.1:%1/v1").arg(probe.serverPort());
        probe.close();
        QVERIFY(registry.update(ollama));
        message = dialog.testConnection(QStringLiteral("ollama"), &ok);
        QVERIFY(!ok);
        QVERIFY2(message.contains(QStringLiteral("Is the server running")), qPrintable(message));

        // Claude Code: the fake CLI answers --version by printing its events
        // and exiting 0, which counts as found.
        message = dialog.testConnection(QStringLiteral("claude-code"), &ok);
        QVERIFY2(ok, qPrintable(message));
        claude.baseUrl = QStringLiteral("no-such-claude-xyz");
        QVERIFY(registry.update(claude));
        message = dialog.testConnection(QStringLiteral("claude-code"), &ok);
        QVERIFY(!ok);
        QVERIFY(message.contains(QStringLiteral("not found")));
    }

    void agentDialogEditsEverything()
    {
        auto ws = core::Workspace::createDefault(QStringLiteral("D"));
        core::ProviderRegistry providers;
        core::Agent agent;
        agent.id = QStringLiteral("a1");
        agent.name = QStringLiteral("Ada");
        agent.roleId = QStringLiteral("coder");
        agent.provider = { QStringLiteral("ollama"), QStringLiteral("qwen2.5-coder:14b") };
        agent.permissions.allowedCommands = { QStringLiteral("pytest") };
        agent.permissions.gitActions = { QStringLiteral("status") };
        gui::AgentDialog dialog(*ws, providers, agent, false);

        // Unchanged, it gives back the same agent.
        QCOMPARE(dialog.agent(), agent);

        auto* name = dialog.findChildren<QLineEdit*>().first();
        name->setText(QStringLiteral("  Ada Prime "));
        auto* provider = dialog.findChildren<QComboBox*>().at(1);
        provider->setCurrentIndex(provider->findData(QStringLiteral("polystrata")));
        const core::Agent edited = dialog.agent();
        QCOMPARE(edited.name, QStringLiteral("Ada Prime"));
        QCOMPARE(edited.provider.providerId, QStringLiteral("polystrata"));
        QCOMPARE(edited.id, QStringLiteral("a1")); // identity kept

        QCOMPARE(gui::AgentDialog::splitList(QStringLiteral(" python, pytest ,\n\npytest,git ")),
            QStringList(
                { QStringLiteral("python"), QStringLiteral("pytest"), QStringLiteral("git") }));
    }

private:
    QTemporaryDir m_settingsDir;
};

QTEST_MAIN(TestRunPanels)
#include "tst_runpanels.moc"
