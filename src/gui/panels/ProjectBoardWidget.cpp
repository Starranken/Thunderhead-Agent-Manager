#include "gui/panels/ProjectBoardWidget.h"

#include "core/model/Workspace.h"
#include "core/runtime/RuntimeManager.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace thunderhead::gui {

using core::TaskStatus;
using core::Workspace;

namespace {

constexpr int kTaskIdRole = Qt::UserRole;

const std::array<TaskStatus, 6> kColumns = {
    TaskStatus::Backlog,
    TaskStatus::Todo,
    TaskStatus::InProgress,
    TaskStatus::Review,
    TaskStatus::Done,
    TaskStatus::Blocked,
};

QString statusTitle(TaskStatus status)
{
    switch (status) {
    case TaskStatus::Backlog:
        return ProjectBoardWidget::tr("Backlog");
    case TaskStatus::Todo:
        return ProjectBoardWidget::tr("To do");
    case TaskStatus::InProgress:
        return ProjectBoardWidget::tr("In progress");
    case TaskStatus::Review:
        return ProjectBoardWidget::tr("Review");
    case TaskStatus::Done:
        return ProjectBoardWidget::tr("Done");
    case TaskStatus::Blocked:
        return ProjectBoardWidget::tr("Blocked");
    }
    return {};
}

} // namespace

ProjectBoardWidget::ProjectBoardWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("projectBoard"));
    auto* layout = new QVBoxLayout(this);

    auto* top = new QHBoxLayout;
    m_roomPicker = new QComboBox(this);
    m_roomPicker->setObjectName(QStringLiteral("board.roomPicker"));
    m_roomPicker->setMinimumContentsLength(16);
    connect(m_roomPicker, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_roomId = index >= 0 ? m_roomPicker->itemData(index).toString() : QString();
        refreshCards();
    });
    m_addButton = new QPushButton(tr("Add Task..."), this);
    m_addButton->setObjectName(QStringLiteral("board.addTask"));
    connect(m_addButton, &QPushButton::clicked, this, &ProjectBoardWidget::addTask);
    top->addWidget(new QLabel(tr("Project:"), this));
    top->addWidget(m_roomPicker);
    top->addWidget(m_addButton);
    top->addStretch(1);
    layout->addLayout(top);

    m_emptyHint = new QLabel(tr("No project rooms yet. Right-click empty space in the world to "
                                "create one."),
        this);
    m_emptyHint->setEnabled(false);
    layout->addWidget(m_emptyHint);

    auto* columns = new QHBoxLayout;
    for (size_t i = 0; i < kColumns.size(); ++i) {
        auto* column = new QVBoxLayout;
        m_headers[i] = new QLabel(this);
        m_columns[i] = new QListWidget(this);
        m_columns[i]->setObjectName(QStringLiteral("board.column.") + core::nameOf(kColumns[i]));
        m_columns[i]->setWordWrap(true);
        m_columns[i]->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_columns[i], &QListWidget::customContextMenuRequested, this,
            [this, i](const QPoint& pos) { showCardMenu(m_columns[i], pos); });
        connect(m_columns[i], &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem* item) { editTask(item->data(kTaskIdRole).toString()); });
        column->addWidget(m_headers[i]);
        column->addWidget(m_columns[i], 1);
        columns->addLayout(column, 1);
    }
    layout->addLayout(columns, 1);

    rebuildRoomList();
}

void ProjectBoardWidget::setWorkspace(core::Workspace* workspace)
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    m_workspace = workspace;
    m_roomId.clear();
    if (m_workspace) {
        m_connections << connect(
            m_workspace, &Workspace::entityAdded, this, [this](Workspace::EntityKind kind) {
                if (kind == Workspace::EntityKind::Room)
                    rebuildRoomList();
                else
                    refreshCards();
            });
        m_connections << connect(
            m_workspace, &Workspace::entityChanged, this, [this](Workspace::EntityKind kind) {
                if (kind == Workspace::EntityKind::Room)
                    rebuildRoomList();
                else
                    refreshCards();
            });
        m_connections << connect(
            m_workspace, &Workspace::entityRemoved, this, [this](Workspace::EntityKind kind) {
                if (kind == Workspace::EntityKind::Room)
                    rebuildRoomList();
                else
                    refreshCards();
            });
    }
    rebuildRoomList();
}

void ProjectBoardWidget::setRuntime(core::RuntimeManager* runtime)
{
    m_runtime = runtime;
}

void ProjectBoardWidget::showRoom(const QString& roomId)
{
    const int index = m_roomPicker->findData(roomId);
    if (index >= 0)
        m_roomPicker->setCurrentIndex(index);
}

int ProjectBoardWidget::cardCount(TaskStatus status) const
{
    return m_columns[static_cast<size_t>(status)]->count();
}

void ProjectBoardWidget::rebuildRoomList()
{
    const QString keep = m_roomId;
    {
        const QSignalBlocker blocker(m_roomPicker);
        m_roomPicker->clear();
        if (m_workspace) {
            for (const core::Room& room : m_workspace->rooms()) {
                if (room.kind == core::RoomKind::Project)
                    m_roomPicker->addItem(room.name, room.id);
            }
        }
        const int index = m_roomPicker->findData(keep);
        m_roomPicker->setCurrentIndex(index >= 0 ? index : (m_roomPicker->count() > 0 ? 0 : -1));
    }
    m_roomId = m_roomPicker->currentData().toString();
    const bool hasRooms = m_roomPicker->count() > 0;
    m_roomPicker->setEnabled(hasRooms);
    m_addButton->setEnabled(hasRooms);
    m_emptyHint->setVisible(!hasRooms);
    refreshCards();
}

void ProjectBoardWidget::refreshCards()
{
    for (size_t i = 0; i < kColumns.size(); ++i)
        m_columns[i]->clear();

    if (m_workspace && !m_roomId.isEmpty()) {
        for (const core::Task& task : m_workspace->tasksInRoom(m_roomId)) {
            const core::Agent* assignee = m_workspace->agent(task.assigneeId);
            QString text = assignee ? tr("%1\n— %2").arg(task.title, assignee->name) : task.title;
            // A chain: what it waits for.
            QStringList waits;
            for (const QString& dep : task.dependsOn) {
                const core::Task* d = m_workspace->task(dep);
                if (d && d->status != core::TaskStatus::Done)
                    waits << d->title;
            }
            if (!waits.isEmpty())
                text += QLatin1Char('\n') + tr("⏳ after %1").arg(waits.join(QStringLiteral(", ")));
            else if (task.startWhenReady)
                text += QLatin1Char('\n') + tr("⏳ starting soon");
            auto* item = new QListWidgetItem(text);
            item->setData(kTaskIdRole, task.id);
            item->setToolTip(task.description.isEmpty() ? task.title : task.description);
            m_columns[static_cast<size_t>(task.status)]->addItem(item);
        }
    }
    for (size_t i = 0; i < kColumns.size(); ++i)
        m_headers[i]->setText(QStringLiteral("<b>%1</b> (%2)")
                                  .arg(statusTitle(kColumns[i]))
                                  .arg(m_columns[i]->count()));
}

void ProjectBoardWidget::addTask()
{
    if (!m_workspace || m_roomId.isEmpty())
        return;
    bool ok = false;
    const QString title
        = QInputDialog::getText(this, tr("Add Task"), tr("Task title:"), QLineEdit::Normal, {}, &ok)
              .trimmed();
    if (!ok || title.isEmpty())
        return;
    core::Task task;
    task.roomId = m_roomId;
    task.title = title;
    QString error;
    if (!m_workspace->addTask(task, &error))
        QMessageBox::warning(this, tr("Add Task"), error);
}

void ProjectBoardWidget::editTask(const QString& taskId)
{
    const core::Task* task = m_workspace ? m_workspace->task(taskId) : nullptr;
    if (!task)
        return;
    bool ok = false;
    const QString title = QInputDialog::getText(
        this, tr("Edit Task"), tr("Title:"), QLineEdit::Normal, task->title, &ok)
                              .trimmed();
    if (!ok || title.isEmpty())
        return;
    const QString description = QInputDialog::getMultiLineText(
        this, tr("Edit Task"), tr("Description:"), task->description, &ok);
    if (!ok)
        return;
    core::Task edited = *m_workspace->task(taskId);
    edited.title = title;
    edited.description = description.trimmed();
    QString error;
    if (!m_workspace->updateTask(edited, &error))
        QMessageBox::warning(this, tr("Edit Task"), error);
}

void ProjectBoardWidget::setStatus(const QString& taskId, TaskStatus status)
{
    const core::Task* task = m_workspace ? m_workspace->task(taskId) : nullptr;
    if (!task || task->status == status)
        return;
    core::Task changed = *task;
    changed.status = status;
    m_workspace->updateTask(changed);
}

void ProjectBoardWidget::setAssignee(const QString& taskId, const QString& agentId)
{
    const core::Task* task = m_workspace ? m_workspace->task(taskId) : nullptr;
    if (!task || task->assigneeId == agentId)
        return;
    core::Task changed = *task;
    changed.assigneeId = agentId;
    m_workspace->updateTask(changed);
}

void ProjectBoardWidget::showCardMenu(QListWidget* column, const QPoint& pos)
{
    QListWidgetItem* item = column->itemAt(pos);
    if (!item || !m_workspace)
        return;
    const QString taskId = item->data(kTaskIdRole).toString();
    const core::Task* task = m_workspace->task(taskId);
    if (!task)
        return;

    QMenu menu(this);
    if (m_runtime) {
        const core::Agent* assignee = m_workspace->agent(task->assigneeId);
        if (assignee && m_runtime->runningTask(assignee->id) == taskId) {
            const QString agentId = assignee->id;
            menu.addAction(tr("Stop %1").arg(assignee->name), this, [this, agentId] {
                if (m_runtime)
                    m_runtime->stopAgent(agentId);
            });
        } else {
            QAction* run = menu.addAction(assignee ? tr("Run with %1").arg(assignee->name)
                                                   : tr("Run (assign an agent first)"),
                this, [this, taskId] {
                    QString error;
                    if (m_runtime && !m_runtime->startTask(taskId, &error))
                        QMessageBox::warning(this, tr("Run Task"), error);
                });
            run->setEnabled(assignee != nullptr);
        }
        menu.addSeparator();
    }
    menu.addAction(tr("Edit..."), this, [this, taskId] { editTask(taskId); });

    QMenu* move = menu.addMenu(tr("Move To"));
    for (TaskStatus status : kColumns) {
        QAction* action = move->addAction(
            statusTitle(status), this, [this, taskId, status] { setStatus(taskId, status); });
        action->setEnabled(status != task->status);
    }

    QMenu* assign = menu.addMenu(tr("Assign To"));
    assign->addAction(tr("Nobody"), this, [this, taskId] { setAssignee(taskId, QString()); });
    assign->addSeparator();
    for (const core::Agent& agent : m_workspace->agents()) {
        const QString agentId = agent.id;
        QAction* action = assign->addAction(
            agent.name, this, [this, taskId, agentId] { setAssignee(taskId, agentId); });
        action->setCheckable(true);
        action->setChecked(agent.id == task->assigneeId);
    }

    menu.addSeparator();
    menu.addAction(tr("Delete"), this, [this, taskId] {
        if (m_workspace)
            m_workspace->removeTask(taskId);
    });
    menu.exec(column->viewport()->mapToGlobal(pos));
}

} // namespace thunderhead::gui
