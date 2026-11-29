#include "core/model/Workspace.h"
#include "core/providers/ProviderRegistry.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/secrets/SecretStore.h"
#include "core/spending/SpendLedger.h"
#include "gui/dialogs/ProviderSettingsDialog.h"
#include "gui/MainWindow.h"
#include "gui/panels/ApprovalPanel.h"
#include "gui/panels/DebugPanel.h"
#include "gui/panels/SpendingView.h"
#include "gui/WorldView.h"

#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>

using namespace thunderhead;
using core::ActionKind;
using core::AgentState;
using core::Verdict;

namespace {

const QString kAda = QStringLiteral("example-ada");
const QString kScript = QStringLiteral("example-python-script");

QPushButton* buttonOnCard(gui::ApprovalPanel* panel, int card, const char* name)
{
    const auto cards = panel->findChildren<QFrame*>(QStringLiteral("approvals.card"));
    if (card >= cards.size())
        return nullptr;
    return cards.at(card)->findChild<QPushButton*>(QString::fromLatin1(name));
}

} // namespace

class TestSafetyPanels : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(m_settingsDir.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("ThunderheadTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_safetypanels"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    }

    void cleanupTestCase() { QFile::remove(core::ProviderRegistry::defaultPath()); }

    // ---------------------------------------------------------------- Approvals

    void approvalCardsApproveAndDeny()
    {
        QTemporaryDir dir;
        gui::MainWindow w;
        QVERIFY(w.createWorkspace(QStringLiteral("A"), dir.path(), true, nullptr));
        gui::ApprovalPanel* panel = w.approvalPanel();
        QCOMPARE(panel->cardCount(), 0);

        const QString push = w.debugPanel()->requestApproval(kAda, 1); // git push
        const QString spend = w.debugPanel()->requestApproval(kAda, 3); // $0.25
        QCOMPARE(panel->cardCount(), 2);
        QCOMPARE(w.activityMonitor()->activity(kAda).state, AgentState::WaitingApproval);
        auto* dock
            = w.findChild<QDockWidget*>(QString::fromLatin1(gui::MainWindow::kApprovalsDock));
        QCOMPARE(dock->windowTitle(), QStringLiteral("Approvals (2)"));

        // Neither push nor spending can be remembered: no "Always Allow".
        QVERIFY(!buttonOnCard(panel, 0, "approvals.always"));
        QVERIFY(!buttonOnCard(panel, 1, "approvals.always"));

        buttonOnCard(panel, 0, "approvals.approve")->click();
        QCOMPARE(w.approvalQueue()->request(push)->status, core::ApprovalRequest::Status::Approved);
        QCOMPARE(panel->cardCount(), 1);
        buttonOnCard(panel, 0, "approvals.deny")->click();
        QCOMPARE(w.approvalQueue()->request(spend)->status, core::ApprovalRequest::Status::Denied);
        QCOMPARE(panel->cardCount(), 0);
        QCOMPARE(dock->windowTitle(), QStringLiteral("Approvals"));
        QCOMPARE(w.activityMonitor()->activity(kAda).state, AgentState::Idle);
        QCOMPARE(panel->findChild<QListWidget*>(QStringLiteral("approvals.history"))->count(), 2);
    }

    void alwaysAllowAddsThePermission()
    {
        QTemporaryDir dir;
        gui::MainWindow w;
        QVERIFY(w.createWorkspace(QStringLiteral("A"), dir.path(), true, nullptr));
        core::Room room = *w.workspace()->room(kScript);
        room.location = { core::LocationKind::Local, dir.path() };
        QVERIFY(w.workspace()->updateRoom(room));

        core::ActionRequest pip;
        pip.agentId = kAda;
        pip.kind = ActionKind::RunCommand;
        pip.program = QStringLiteral("pip");
        QCOMPARE(w.makeEnforcer()->check(pip).verdict, Verdict::NeedsApproval);

        w.debugPanel()->requestApproval(kAda, 0); // "pip install requests"
        QPushButton* always = buttonOnCard(w.approvalPanel(), 0, "approvals.always");
        QVERIFY(always);
        always->click();

        QVERIFY(w.workspace()->agent(kAda)->permissions.allowedCommands.contains(
            QStringLiteral("pip")));
        QVERIFY(w.makeEnforcer()->check(pip).allowed());
        QVERIFY(w.isWorkspaceModified()); // the new permission is saved with the workspace
    }

    void switchingWorkspacesCancelsApprovals()
    {
        QTemporaryDir a, b;
        gui::MainWindow w;
        QVERIFY(w.createWorkspace(QStringLiteral("A"), a.path(), true, nullptr));
        const QString id = w.debugPanel()->requestApproval(kAda, 1);
        QVERIFY(w.createWorkspace(QStringLiteral("B"), b.path(), false, nullptr));
        QCOMPARE(w.approvalQueue()->pendingCount(), 0);
        QCOMPARE(w.approvalPanel()->cardCount(), 0);
        QVERIFY(!w.approvalQueue()->request(id)); // history cleared too
    }

    // ---------------------------------------------------------------- Pause

    void pauseStopsEverything()
    {
        QTemporaryDir dir;
        gui::MainWindow w;
        QVERIFY(w.createWorkspace(QStringLiteral("A"), dir.path(), true, nullptr));
        auto* pause = w.findChild<QAction*>(QStringLiteral("action.pauseAll"));
        QVERIFY(pause);

        core::ActionRequest status;
        status.agentId = kAda;
        status.kind = ActionKind::Git;
        status.gitAction = QStringLiteral("status");
        status.workingDir = dir.path();
        core::Room room = *w.workspace()->room(kScript);
        room.location = { core::LocationKind::Local, dir.path() };
        QVERIFY(w.workspace()->updateRoom(room));
        QVERIFY(w.makeEnforcer()->check(status).allowed());

        pause->trigger();
        QVERIFY(w.safetySwitch()->isPaused());
        QCOMPARE(w.makeEnforcer()->check(status).verdict, Verdict::Deny);
        QVERIFY(w.worldView()->pausedOverlay());
        QVERIFY(!w.findChild<QLabel*>(QStringLiteral("pausedLabel"))->isHidden());
        QCOMPARE(pause->text(), QStringLiteral("Resume Agents"));

        pause->trigger();
        QVERIFY(!w.safetySwitch()->isPaused());
        QVERIFY(w.makeEnforcer()->check(status).allowed());
        QVERIFY(!w.worldView()->pausedOverlay());
    }

    // ---------------------------------------------------------------- Spending

    void spendingViewShowsTheLedger()
    {
        QTemporaryDir dir;
        gui::MainWindow w;
        QVERIFY(w.createWorkspace(QStringLiteral("A"), dir.path(), true, nullptr));
        QVERIFY(w.spendLedger()->isOpen());
        QVERIFY(QFile::exists(QDir(dir.path()).filePath(QStringLiteral("ledger.sqlite"))));

        core::UsageRecord paid;
        paid.providerId = QStringLiteral("anthropic");
        paid.agentId = kAda;
        paid.roomId = kScript;
        paid.billing = core::BillingKind::ApiKey;
        paid.costUsd = 1.25;
        QVERIFY(w.spendLedger()->record(paid));
        QVERIFY(w.debugPanel()->recordUsage(QStringLiteral("example-grace"))); // ollama: free
        QVERIFY(w.debugPanel()->recordUsage(core::Workspace::thunderheadRoomId())); // subscription

        gui::SpendingView* view = w.spendingView();
        QCOMPARE(view->totalText(), QStringLiteral("$1.25 spent"));
        QCOMPARE(view->providerTable()->rowCount(), 3);
        QCOMPARE(view->providerTable()->item(0, 4)->text(), QStringLiteral("$1.25")); // most first
        QVERIFY(view->providerTable()->item(1, 0)->text().contains(QStringLiteral("Ollama"))
            || view->providerTable()->item(2, 0)->text().contains(QStringLiteral("Ollama")));
        QCOMPARE(view->agentTable()->rowCount(), 3);
        QCOMPARE(view->agentTable()->item(0, 0)->text(), QStringLiteral("Ada"));
        bool sawThunderhead = false;
        for (int r = 0; r < view->agentTable()->rowCount(); ++r)
            sawThunderhead
                |= view->agentTable()->item(r, 0)->text() == QStringLiteral("The Thunderhead");
        QVERIFY(sawThunderhead);
        QCOMPARE(view->projectTable()->item(0, 0)->text(), QStringLiteral("Python Script"));

        auto* split = view->findChild<QLabel*>(QStringLiteral("spending.split"));
        QVERIFY(split->text().contains(QStringLiteral("API keys")));
        QVERIFY(split->text().contains(QStringLiteral("Subscriptions")));
        QVERIFY(split->text().contains(QStringLiteral("Local models")));

        // Each workspace has its own ledger.
        QTemporaryDir other;
        QVERIFY(w.createWorkspace(QStringLiteral("B"), other.path(), false, nullptr));
        QCOMPARE(view->totalText(), QStringLiteral("$0.00 spent"));
        QVERIFY(w.openWorkspace(dir.path(), nullptr));
        QCOMPARE(view->totalText(), QStringLiteral("$1.25 spent"));
    }

    // ---------------------------------------------------------------- Providers

    void providerKeysGoToTheSecretStoreOnly()
    {
        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath(QStringLiteral("providers.json"));
        core::ProviderRegistry registry;
        core::ProviderConfig openai;
        openai.id = QStringLiteral("openai");
        openai.displayName = QStringLiteral("OpenAI");
        openai.kind = core::ProviderKind::OpenAICompatible;
        openai.billing = core::BillingKind::ApiKey;
        openai.baseUrl = QStringLiteral("https://api.openai.com/v1");
        QVERIFY(registry.add(openai));
        core::MemorySecretStore secrets;

        gui::ProviderSettingsDialog dialog(&registry, &secrets, path);
        QCOMPARE(dialog.table()->rowCount(), 4);
        QVERIFY(dialog.saveApiKey(QStringLiteral("openai"), QStringLiteral("  sk-test-123  ")));
        QVERIFY(registry.provider(QStringLiteral("openai"))->hasStoredKey);
        QCOMPARE(secrets.count(), 1);

        // The key is in the store (trimmed) and not in the saved settings.
        QString stored;
        secrets.readSecret(
            openai.secretKey(), [&](bool, const QString& v, const QString&) { stored = v; });
        QTRY_COMPARE(stored, QStringLiteral("sk-test-123"));
        {
            // Closed again at once: Windows cannot replace a file that is open.
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QVERIFY(!file.readAll().contains("sk-test-123"));
        }

        QVERIFY(dialog.removeApiKey(QStringLiteral("openai")));
        QVERIFY(!registry.provider(QStringLiteral("openai"))->hasStoredKey);
        QCOMPARE(secrets.count(), 0);
        QVERIFY(!dialog.saveApiKey(QStringLiteral("openai"), QStringLiteral("   "))); // empty key
    }

    void mainWindowHasProvidersAndASecretStore()
    {
        gui::MainWindow w;
        QVERIFY(w.findChild<QAction*>(QStringLiteral("action.providers")));
        QVERIFY(w.providerRegistry()->provider(QStringLiteral("claude-code")));
        QVERIFY(w.secretStore());
        w.setSecretStore(std::make_unique<core::MemorySecretStore>());
        QVERIFY(w.secretStore()->isAvailable());
    }

private:
    QTemporaryDir m_settingsDir;
};

QTEST_MAIN(TestSafetyPanels)
#include "tst_safetypanels.moc"
