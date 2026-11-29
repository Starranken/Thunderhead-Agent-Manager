#include "gui/MainWindow.h"

#include "core/AppInfo.h"
#include "gui/PlaceholderPanel.h"
#include "gui/WorldView.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDockWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>

namespace thunderhead::gui {

namespace {

constexpr int kLayoutVersion = 1; // bump when dock layout changes incompatibly

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
    , m_worldView(new WorldView(this))
{
    setObjectName(QStringLiteral("mainWindow"));
    setWindowTitle(core::AppInfo::name());
    resize(1440, 900);
    setCentralWidget(m_worldView);
    setDockNestingEnabled(true);

    addPanelDock(kChatDock, tr("Thunderhead"),
        new PlaceholderPanel(tr("Thunderhead chat"),
            tr("Talk to the Thunderhead, give it goals and answer its "
               "approval requests."),
            QStringLiteral("M5")),
        Qt::RightDockWidgetArea);
    addPanelDock(kInspectorDock, tr("Agent Inspector"),
        new PlaceholderPanel(tr("Agent inspector"),
            tr("Click an agent to see its task, state, live output, "
               "tool calls and errors."),
            QStringLiteral("M2/M4")),
        Qt::RightDockWidgetArea);
    addPanelDock(kBoardDock, tr("Project Board"),
        new PlaceholderPanel(tr("Project board"),
            tr("Tasks for the selected room, from backlog to done."), QStringLiteral("M2")),
        Qt::BottomDockWidgetArea);
    addPanelDock(kApprovalsDock, tr("Approvals"),
        new PlaceholderPanel(tr("Approvals"),
            tr("Requests waiting for your decision: spending, remote "
               "pushes, new teams and other real-world actions."),
            QStringLiteral("M3")),
        Qt::BottomDockWidgetArea);
    addPanelDock(kSpendingDock, tr("Spending"),
        new PlaceholderPanel(tr("Spending"),
            tr("Central spending total, with a view for each provider, "
               "project and agent."),
            QStringLiteral("M3")),
        Qt::BottomDockWidgetArea);

    // Chat and inspector share the right column as tabs; chat in front.
    tabifyDockWidget(findChild<QDockWidget*>(kChatDock), findChild<QDockWidget*>(kInspectorDock));
    findChild<QDockWidget*>(kChatDock)->raise();

    createMenus();
    statusBar()->showMessage(tr("Ready · v%1").arg(core::AppInfo::versionString()));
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

    // Workspace actions arrive with persistence in M1; shown now so the menu is complete.
    for (const QString& label : { tr("&New Workspace"), tr("&Open Workspace..."), tr("&Save") }) {
        QAction* action = fileMenu->addAction(label);
        action->setEnabled(false);
    }
    fileMenu->addSeparator();
    QAction* quit = fileMenu->addAction(tr("&Quit"), this, &QWidget::close);
    quit->setShortcut(QKeySequence::Quit);

    QMenu* viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->setObjectName(QStringLiteral("menu.view"));
    for (QDockWidget* dock : std::as_const(m_docks))
        viewMenu->addAction(dock->toggleViewAction());

    QMenu* helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->addAction(tr("&About %1").arg(core::AppInfo::name()), this, &MainWindow::showAbout);
    helpMenu->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);
}

void MainWindow::showAbout()
{
    QMessageBox::about(this, tr("About %1").arg(core::AppInfo::name()),
        tr("<h3>%1</h3><p>Version %2</p>"
           "<p>A manager for teams of AI agents, directed by the Thunderhead.</p>"
           "<p>Licensed under the Apache License 2.0.<br><a href=\"%3\">%3</a></p>")
            .arg(core::AppInfo::name(), core::AppInfo::versionString(), core::AppInfo::homepage()));
}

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
    saveLayout();
    event->accept();
}

} // namespace thunderhead::gui
