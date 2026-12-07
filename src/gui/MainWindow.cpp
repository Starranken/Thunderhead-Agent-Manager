#include "gui/MainWindow.h"

#include "core/AppInfo.h"
#include "core/mcp/McpServer.h"
#include "core/model/ExampleWorkspace.h"
#include "core/model/Workspace.h"
#include "core/persistence/WorkspaceStore.h"
#include "core/safety/PermissionEnforcer.h"
#include "gui/dialogs/AgentDialog.h"
#include "gui/dialogs/ModelsDialog.h"
#include "gui/dialogs/ProviderSettingsDialog.h"
#include "gui/panels/AgentInspector.h"
#include "gui/panels/ApprovalPanel.h"
#include "gui/panels/DebugPanel.h"
#include "gui/panels/ProjectBoardWidget.h"
#include "gui/panels/SpendingView.h"
#include "gui/panels/ThunderheadChat.h"
#include "gui/world/WorldScene.h"
#include "gui/WorldView.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>
#include <QToolBar>

namespace thunderhead::gui {

using core::Workspace;
using core::WorkspaceStore;

namespace {

constexpr int kLayoutVersion = 2; // bump when the default dock layout changes
constexpr const char* kLastWorkspaceKey = "workspace/lastDir";
constexpr const char* kThunderheadModelKey = "thunderhead/model";

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
    , m_worldView(new WorldView(this))
{
    setObjectName(QStringLiteral("mainWindow"));
    resize(1440, 900);
    setCentralWidget(m_worldView);
    setDockNestingEnabled(true);

    m_chatPanel = new ThunderheadChat(this);
    addPanelDock(kChatDock, tr("Thunderhead"), m_chatPanel, Qt::RightDockWidgetArea);
    m_inspector = new AgentInspector(this);
    addPanelDock(kInspectorDock, tr("Agent Inspector"), m_inspector, Qt::RightDockWidgetArea);
    m_board = new ProjectBoardWidget(this);
    addPanelDock(kBoardDock, tr("Project Board"), m_board, Qt::BottomDockWidgetArea);
    m_approvalPanel = new ApprovalPanel(this);
    QDockWidget* approvalsDock
        = addPanelDock(kApprovalsDock, tr("Approvals"), m_approvalPanel, Qt::RightDockWidgetArea);
    m_spendingView = new SpendingView(this);
    addPanelDock(kSpendingDock, tr("Spending"), m_spendingView, Qt::RightDockWidgetArea);

    // Safety: approvals, "always allow", and the global pause.
    m_secrets = core::SecretStore::createSystemStore();
    m_providers.load(core::ProviderRegistry::defaultPath()); // defaults if missing or unreadable
    m_catalog.load(core::ModelCatalog::defaultPath());
    m_catalog.setAutoSavePath(core::ModelCatalog::defaultPath());
    m_health = std::make_unique<core::ProviderHealth>(&m_providers, m_secrets.get(), &m_catalog);
    connect(&m_providers, &core::ProviderRegistry::changed, this, [this] { m_health->forget(); });
    connect(&m_approvals, &core::ApprovalQueue::countChanged, this, [approvalsDock](int n) {
        approvalsDock->setWindowTitle(n > 0 ? tr("Approvals (%1)").arg(n) : tr("Approvals"));
    });
    connect(&m_approvals, &core::ApprovalQueue::submitted, this, [this] {
        QApplication::alert(this); // flash the taskbar entry
        statusBar()->showMessage(tr("An agent is waiting for your approval."), 6000);
    });
    connect(&m_approvals, &core::ApprovalQueue::decided, this, [this](const QString& id) {
        const core::ApprovalRequest* request = m_approvals.request(id);
        if (request && m_workspace
            && core::PermissionEnforcer::applyRememberedGrant(*m_workspace, *request))
            statusBar()->showMessage(
                tr("Permission added: %1").arg(request->action.describe()), 6000);
    });

    m_debugPanel = new DebugPanel(this);
    QDockWidget* debugDock
        = addPanelDock(kDebugDock, tr("Debug"), m_debugPanel, Qt::LeftDockWidgetArea);
    debugDock->hide(); // View > Debug shows it

    // The right column holds chat, inspector, approvals and spending as tabs
    // (chat in front); the board gets the full width along the bottom.
    QDockWidget* chat = findChild<QDockWidget*>(kChatDock);
    for (const char* name : { kInspectorDock, kApprovalsDock, kSpendingDock })
        tabifyDockWidget(chat, findChild<QDockWidget*>(name));
    chat->raise();
    resizeDocks({ chat }, { 420 }, Qt::Horizontal);

    // World -> panels.
    WorldScene* scene = m_worldView->worldScene();
    connect(scene, &WorldScene::agentSelected, m_inspector, &AgentInspector::showAgent);
    connect(scene, &WorldScene::inspectRequested, this,
        [this] { findChild<QDockWidget*>(kInspectorDock)->raise(); });
    connect(scene, &WorldScene::thunderheadClicked, this, [this] {
        QDockWidget* dock = findChild<QDockWidget*>(kChatDock);
        dock->show();
        dock->raise();
    });
    connect(scene, &WorldScene::roomSelected, m_board, &ProjectBoardWidget::showRoom);
    connect(scene, &WorldScene::editAgentRequested, this, &MainWindow::editAgentInteractive);
    connect(scene, &WorldScene::newAgentRequested, this, &MainWindow::newAgentInteractive);
    connect(scene, &WorldScene::boardRequested, this, [this](const QString& roomId) {
        m_board->showRoom(roomId);
        QDockWidget* dock = findChild<QDockWidget*>(kBoardDock);
        dock->show();
        dock->raise();
    });
    attachPanels();

    createMenus();
    createSafetyToolbar();

    m_pausedLabel = new QLabel(tr("All agents paused"), this);
    m_pausedLabel->setObjectName(QStringLiteral("pausedLabel"));
    m_pausedLabel->setStyleSheet(
        QStringLiteral("color: white; background: #c0392b; padding: 1px 6px;"));
    m_pausedLabel->hide();
    statusBar()->addPermanentWidget(m_pausedLabel);
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setObjectName(QStringLiteral("workspaceSummary"));
    statusBar()->addPermanentWidget(m_summaryLabel);
    statusBar()->showMessage(tr("Ready · v%1").arg(core::AppInfo::versionString()));

    updateWindowTitle();
    updateSummary();
}

MainWindow::~MainWindow()
{
    detachPanels();
}

QDockWidget* MainWindow::addPanelDock(
    const char* objectName, const QString& title, QWidget* content, Qt::DockWidgetArea area)
{
    auto* dock = new QDockWidget(title, this);
    dock->setObjectName(QString::fromLatin1(objectName));
    dock->setWidget(content);
    addDockWidget(area, dock);
    m_docks.append(dock);
    return dock;
}

void MainWindow::createMenus()
{
    QMenu* fileMenu = menuBar()->addMenu(tr("&File"));
    fileMenu->setObjectName(QStringLiteral("menu.file"));

    QAction* newAction = fileMenu->addAction(
        tr("&New Workspace..."), this, [this] { newWorkspaceInteractive(false); });
    newAction->setObjectName(QStringLiteral("action.newWorkspace"));
    newAction->setShortcut(QKeySequence::New);

    QAction* exampleAction = fileMenu->addAction(
        tr("New &Example Workspace..."), this, [this] { newWorkspaceInteractive(true); });
    exampleAction->setObjectName(QStringLiteral("action.newExampleWorkspace"));

    QAction* openAction = fileMenu->addAction(
        tr("&Open Workspace..."), this, &MainWindow::openWorkspaceInteractive);
    openAction->setObjectName(QStringLiteral("action.openWorkspace"));
    openAction->setShortcut(QKeySequence::Open);

    m_saveAction = fileMenu->addAction(tr("&Save"), this, &MainWindow::saveWorkspaceInteractive);
    m_saveAction->setObjectName(QStringLiteral("action.saveWorkspace"));
    m_saveAction->setShortcut(QKeySequence::Save);
    m_saveAction->setEnabled(false);

    fileMenu->addSeparator();
    QAction* quit = fileMenu->addAction(tr("&Quit"), this, &QWidget::close);
    quit->setShortcut(QKeySequence::Quit);

    QMenu* viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->setObjectName(QStringLiteral("menu.view"));
    for (QDockWidget* dock : std::as_const(m_docks))
        viewMenu->addAction(dock->toggleViewAction());

    QMenu* settingsMenu = menuBar()->addMenu(tr("&Settings"));
    QAction* providersAction
        = settingsMenu->addAction(tr("&Providers..."), this, &MainWindow::showProviderSettings);
    providersAction->setObjectName(QStringLiteral("action.providers"));
    QAction* modelAction = settingsMenu->addAction(
        tr("&Thunderhead Model..."), this, &MainWindow::chooseThunderheadModel);
    modelAction->setObjectName(QStringLiteral("action.thunderheadModel"));
    QAction* modelsAction
        = settingsMenu->addAction(tr("&Models..."), this, &MainWindow::showModels);
    modelsAction->setObjectName(QStringLiteral("action.models"));

    QMenu* helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->addAction(tr("&About %1").arg(core::AppInfo::name()), this, &MainWindow::showAbout);
    helpMenu->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);
}

void MainWindow::createSafetyToolbar()
{
    QToolBar* toolbar = addToolBar(tr("Safety"));
    toolbar->setObjectName(QStringLiteral("toolbar.safety"));
    toolbar->setMovable(false);
    m_pauseAction = toolbar->addAction(tr("Pause All Agents"));
    m_pauseAction->setObjectName(QStringLiteral("action.pauseAll"));
    m_pauseAction->setCheckable(true);
    m_pauseAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
    m_pauseAction->setToolTip(tr("Stop every agent from acting until you resume (Ctrl+Shift+P)."));
    connect(m_pauseAction, &QAction::toggled, &m_safety, &core::SafetySwitch::setPaused);
    connect(&m_safety, &core::SafetySwitch::pausedChanged, this, [this](bool paused) {
        const QSignalBlocker blocker(m_pauseAction);
        m_pauseAction->setChecked(paused);
        m_pauseAction->setText(paused ? tr("Resume Agents") : tr("Pause All Agents"));
        m_pausedLabel->setVisible(paused);
        m_worldView->setPausedOverlay(paused);
    });
}

void MainWindow::showProviderSettings()
{
    ProviderSettingsDialog dialog(
        &m_providers, m_secrets.get(), core::ProviderRegistry::defaultPath(), this);
    dialog.exec();
}

QString MainWindow::thunderheadModel()
{
    const QString model = QSettings().value(QLatin1String(kThunderheadModelKey)).toString();
    return model.trimmed().isEmpty() ? QString::fromLatin1(core::Thunderhead::kDefaultModel)
                                     : model.trimmed();
}

void MainWindow::chooseThunderheadModel()
{
    const QStringList models
        = { QStringLiteral("opus"), QStringLiteral("fable"), QStringLiteral("sonnet") };
    const QString current = thunderheadModel();
    bool ok = false;
    const QString chosen = QInputDialog::getItem(this, tr("Thunderhead Model"),
        tr("The Claude model the Thunderhead runs on (an alias such as opus, or a full model "
           "name). It takes effect the next time the Thunderhead starts."),
        models.contains(current) ? models : QStringList { current } + models, 0, true, &ok)
                               .trimmed();
    if (!ok || chosen.isEmpty())
        return;
    QSettings().setValue(QLatin1String(kThunderheadModelKey), chosen);
    if (m_thunderhead)
        m_thunderhead->setModel(chosen);
}

void MainWindow::editAgentInteractive(const QString& agentId)
{
    const core::Agent* agent = m_workspace ? m_workspace->agent(agentId) : nullptr;
    if (!agent)
        return;
    AgentDialog dialog(*m_workspace, m_providers, *agent, false, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString error;
    if (!m_workspace->updateAgent(dialog.agent(), &error))
        QMessageBox::warning(this, tr("Edit Agent"), error);
}

void MainWindow::newAgentInteractive(const QString& roomId)
{
    if (!m_workspace)
        return;
    core::Agent agent;
    agent.name = tr("Agent %1").arg(m_workspace->agents().size() + 1);
    agent.roleId = QStringLiteral("coder");
    agent.roomId = roomId;
    agent.provider = { QStringLiteral("ollama"), QString() };
    agent.permissions.gitActions
        = { QStringLiteral("status"), QStringLiteral("diff"), QStringLiteral("log") };
    AgentDialog dialog(*m_workspace, m_providers, agent, true, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    core::Agent created = dialog.agent();
    QString error;
    if (!m_workspace->addAgent(created, &error))
        QMessageBox::warning(this, tr("New Agent"), error);
}

void MainWindow::setSecretStore(std::unique_ptr<core::SecretStore> store)
{
    m_secrets = std::move(store);
    m_health->setSecretStore(m_secrets.get());
    if (m_runtime)
        m_runtime->setSecretStore(m_secrets.get());
}

void MainWindow::showModels()
{
    ModelsDialog dialog(&m_catalog, &m_providers, m_health.get(), &m_ledger, this);
    dialog.exec();
}

void MainWindow::showAbout()
{
    QMessageBox::about(this, tr("About %1").arg(core::AppInfo::name()),
        tr("<h3>%1</h3><p>Version %2</p>"
           "<p>A manager for teams of AI agents, directed by the Thunderhead.</p>"
           "<p>Licensed under the Apache License 2.0.<br><a href=\"%3\">%3</a></p>")
            .arg(core::AppInfo::name(), core::AppInfo::versionString(), core::AppInfo::homepage()));
}

// ------------------------------------------------------------------ Workspace

bool MainWindow::createWorkspace(
    const QString& name, const QString& dir, bool example, QString* error)
{
    if (name.trimmed().isEmpty())
        return fail(error, tr("A workspace needs a name."));
    if (WorkspaceStore::isWorkspaceDir(dir))
        return fail(
            error, tr("%1 already contains a workspace.").arg(QDir::toNativeSeparators(dir)));

    std::unique_ptr<Workspace> workspace = example ? core::createExampleWorkspace(name.trimmed())
                                                   : Workspace::createDefault(name.trimmed());
    if (!WorkspaceStore::save(*workspace, dir, error))
        return false;
    setWorkspace(std::move(workspace), dir);
    return true;
}

bool MainWindow::openWorkspace(const QString& dir, QString* error)
{
    WorkspaceStore::LoadResult result = WorkspaceStore::load(dir);
    if (!result.ok())
        return fail(error, result.error);
    setWorkspace(std::move(result.workspace), dir);
    return true;
}

bool MainWindow::saveWorkspace(QString* error)
{
    if (!m_workspace)
        return fail(error, tr("No workspace is open."));
    if (!WorkspaceStore::save(*m_workspace, m_workspaceDir, error))
        return false;
    setModified(false);
    statusBar()->showMessage(tr("Saved %1").arg(m_workspace->name()), 4000);
    return true;
}

void MainWindow::openStartupWorkspace()
{
    const QString last = QSettings().value(QLatin1String(kLastWorkspaceKey)).toString();
    QString error;
    if (!last.isEmpty() && openWorkspace(last, &error))
        return;
    if (!last.isEmpty()) {
        statusBar()->showMessage(tr("Could not reopen the last workspace: %1")
                                     .arg(error.section(QLatin1Char('\n'), 0, 0)),
            10000);
    }

    // First run (or the last workspace is gone): use the default workspace,
    // creating it if needed.
    const QString name = tr("My Workspace");
    const QString dir = WorkspaceStore::defaultDirFor(name);
    if (WorkspaceStore::isWorkspaceDir(dir) ? openWorkspace(dir, &error)
                                            : createWorkspace(name, dir, false, &error))
        return;
    QMessageBox::warning(this, tr("Workspace"),
        tr("Could not open or create a workspace in %1:\n\n%2")
            .arg(QDir::toNativeSeparators(dir), error));
}

void MainWindow::detachPanels()
{
    // The Thunderhead first (it uses the runs), then the runs: they hold on
    // to the workspace.
    m_chatPanel->setSources(nullptr, nullptr, nullptr);
    m_thunderhead.reset();
    m_board->setRuntime(nullptr);
    m_worldView->worldScene()->setRuntime(nullptr);
    m_runtime.reset();
    m_debugPanel->setDemoRunning(false);
    m_worldView->worldScene()->setWorkspace(nullptr, nullptr);
    m_inspector->setSources(nullptr, nullptr);
    m_board->setWorkspace(nullptr);
    m_debugPanel->setSources(nullptr, nullptr, nullptr);
    m_debugPanel->setSafetySources(nullptr, nullptr, nullptr);
    m_approvalPanel->setSources(nullptr, nullptr);
    m_spendingView->setSources(nullptr, nullptr, nullptr);
}

void MainWindow::attachPanels()
{
    Workspace* ws = m_workspace.get();
    m_worldView->worldScene()->setWorkspace(ws, &m_activity);
    m_inspector->setSources(ws, &m_activity);
    m_board->setWorkspace(ws);
    m_debugPanel->setSources(ws, &m_activity, m_worldView->worldScene());
    m_debugPanel->setSafetySources(&m_approvals, &m_ledger, &m_providers);
    m_approvalPanel->setSources(&m_approvals, ws);
    m_spendingView->setSources(&m_ledger, ws, &m_providers);
    if (ws) {
        m_runtime = std::make_unique<core::RuntimeManager>(
            *ws, m_workspaceDir, &m_activity, &m_approvals, &m_safety, &m_ledger, &m_providers);
        connect(m_runtime.get(), &core::RuntimeManager::runEnded, this,
            [this](const QString& agentId, const QString&, core::RunOutcome outcome,
                const QString& summary) {
                const core::Agent* agent = m_workspace ? m_workspace->agent(agentId) : nullptr;
                statusBar()->showMessage(
                    tr("%1 %2 a task%3")
                        .arg(agent ? agent->name : agentId, core::displayName(outcome),
                            summary.isEmpty() ? QString()
                                              : QStringLiteral(": ") + summary.left(120)),
                    10000);
            });
        m_runtime->setSecretStore(m_secrets.get());
        m_runtime->setModelCatalog(&m_catalog);
        m_board->setRuntime(m_runtime.get());
        m_worldView->worldScene()->setRuntime(m_runtime.get());

        core::ThunderheadContext context;
        context.workspace = ws;
        context.workspaceDir = m_workspaceDir;
        context.monitor = &m_activity;
        context.approvals = &m_approvals;
        context.safety = &m_safety;
        context.ledger = &m_ledger;
        context.providers = &m_providers;
        context.runtime = m_runtime.get();
        context.health = m_health.get();
        context.catalog = &m_catalog;
        m_thunderhead = std::make_unique<core::Thunderhead>(context);
        m_thunderhead->setModel(thunderheadModel());
        if (!m_thunderhead->mcpServer()->isRunning())
            statusBar()->showMessage(
                tr("The local MCP server did not start: agents on Claude Code cannot ask for "
                   "approval, and the Thunderhead cannot run."),
                15000);
        m_chatPanel->setSources(m_thunderhead.get(), &m_approvals, ws);
    }
}

void MainWindow::setWorkspace(std::unique_ptr<Workspace> workspace, const QString& dir)
{
    // Detach everything from the old workspace before it is destroyed.
    detachPanels();
    m_activity.clear();
    m_approvals.clear(); // pending requests belong to the old workspace's agents

    m_workspace = std::move(workspace);
    m_workspaceDir = QDir(dir).absolutePath();

    // Each workspace has its own spending ledger.
    QString ledgerError;
    if (!m_ledger.open(
            QDir(m_workspaceDir).filePath(QStringLiteral("ledger.sqlite")), &ledgerError))
        statusBar()->showMessage(ledgerError, 10000);
    attachPanels();
    m_worldView->centerOnWorld();
    connect(m_workspace.get(), &Workspace::changed, this, [this] {
        setModified(true);
        updateSummary();
    });
    m_saveAction->setEnabled(true);
    rememberWorkspaceDir(m_workspaceDir);
    setModified(false);
    updateWindowTitle();
    updateSummary();
}

void MainWindow::setModified(bool modified)
{
    m_modified = modified;
    setWindowModified(modified);
}

void MainWindow::updateWindowTitle()
{
    // "[*]" is where Qt shows the unsaved-changes marker.
    if (m_workspace)
        setWindowTitle(tr("%1[*] — %2").arg(m_workspace->name(), core::AppInfo::name()));
    else
        setWindowTitle(core::AppInfo::name());
}

void MainWindow::updateSummary()
{
    if (!m_workspace) {
        m_summaryLabel->setText(tr("No workspace"));
        return;
    }
    // The Thunderhead's room is not counted: it is always there.
    m_summaryLabel->setText(tr("%1 · %2 project rooms · %3 agents · %4 tasks")
                                .arg(m_workspace->name())
                                .arg(m_workspace->rooms().size() - 1)
                                .arg(m_workspace->agents().size())
                                .arg(m_workspace->tasks().size()));
    m_summaryLabel->setToolTip(QDir::toNativeSeparators(m_workspaceDir));
}

void MainWindow::rememberWorkspaceDir(const QString& dir) const
{
    QSettings().setValue(QLatin1String(kLastWorkspaceKey), dir);
}

// ------------------------------------------------------------------ File menu

void MainWindow::newWorkspaceInteractive(bool example)
{
    if (!confirmDiscardOrSave())
        return;

    bool ok = false;
    const QString name
        = QInputDialog::getText(this, example ? tr("New Example Workspace") : tr("New Workspace"),
            tr("Workspace name:"), QLineEdit::Normal, example ? tr("Example") : QString(), &ok)
              .trimmed();
    if (!ok || name.isEmpty())
        return;

    const QString dir = WorkspaceStore::defaultDirFor(name);
    if (WorkspaceStore::isWorkspaceDir(dir)) {
        const auto answer = QMessageBox::question(this, tr("Workspace exists"),
            tr("A workspace named \"%1\" already exists. Open it instead?").arg(name));
        if (answer == QMessageBox::Yes) {
            QString error;
            if (!openWorkspace(dir, &error))
                QMessageBox::warning(this, tr("Open Workspace"), error);
        }
        return;
    }

    QString error;
    if (!createWorkspace(name, dir, example, &error))
        QMessageBox::warning(this, tr("New Workspace"), error);
}

void MainWindow::openWorkspaceInteractive()
{
    if (!confirmDiscardOrSave())
        return;

    QDir().mkpath(WorkspaceStore::workspacesRoot());
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("Open Workspace Folder"), WorkspaceStore::workspacesRoot());
    if (dir.isEmpty())
        return;
    if (!WorkspaceStore::isWorkspaceDir(dir)) {
        QMessageBox::warning(this, tr("Open Workspace"),
            tr("%1 does not contain a workspace (no workspace.json).")
                .arg(QDir::toNativeSeparators(dir)));
        return;
    }

    QString error;
    if (!openWorkspace(dir, &error))
        QMessageBox::warning(this, tr("Open Workspace"), error);
}

void MainWindow::saveWorkspaceInteractive()
{
    QString error;
    if (!saveWorkspace(&error))
        QMessageBox::warning(this, tr("Save Workspace"), error);
}

bool MainWindow::confirmDiscardOrSave()
{
    if (!m_workspace || !m_modified)
        return true;
    const auto answer = QMessageBox::question(this, tr("Unsaved changes"),
        tr("Save changes to \"%1\"?").arg(m_workspace->name()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel)
        return false;
    if (answer == QMessageBox::Save) {
        QString error;
        if (!saveWorkspace(&error)) {
            QMessageBox::warning(this, tr("Save Workspace"), error);
            return false;
        }
    }
    return true;
}

// ------------------------------------------------------------------ Layout

void MainWindow::restoreLayout()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("mainWindow"));
    if (settings.value(QStringLiteral("layoutVersion")).toInt() == kLayoutVersion) {
        restoreGeometry(settings.value(QStringLiteral("geometry")).toByteArray());
        restoreState(settings.value(QStringLiteral("state")).toByteArray(), kLayoutVersion);
    }
    settings.endGroup();
}

void MainWindow::saveLayout() const
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("mainWindow"));
    settings.setValue(QStringLiteral("layoutVersion"), kLayoutVersion);
    settings.setValue(QStringLiteral("geometry"), saveGeometry());
    settings.setValue(QStringLiteral("state"), saveState(kLayoutVersion));
    settings.endGroup();
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (!confirmDiscardOrSave()) {
        event->ignore();
        return;
    }
    saveLayout();
    event->accept();
}

} // namespace thunderhead::gui
