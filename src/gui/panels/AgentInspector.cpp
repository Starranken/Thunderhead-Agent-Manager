#include "gui/panels/AgentInspector.h"

#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"

#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace thunderhead::gui {

using core::Workspace;

namespace {

QLabel* makeValue(QWidget* parent, const char* objectName)
{
    auto* label = new QLabel(parent);
    label->setObjectName(QString::fromLatin1(objectName));
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

QString listOrNone(const QStringList& items)
{
    return items.isEmpty() ? QObject::tr("none") : items.join(QStringLiteral(", "));
}

} // namespace

AgentInspector::AgentInspector(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("agentInspector"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    m_stack = new QStackedWidget(this);
    outer->addWidget(m_stack);

    auto* empty = new QLabel(tr("Click an agent in the world to inspect it."), m_stack);
    empty->setObjectName(QStringLiteral("inspector.empty"));
    empty->setAlignment(Qt::AlignCenter);
    empty->setWordWrap(true);
    empty->setEnabled(false);
    m_stack->addWidget(empty);

    auto* page = new QWidget(m_stack);
    auto* layout = new QVBoxLayout(page);
    m_name = makeValue(page, "inspector.name");
    QFont big = m_name->font();
    big.setPointSizeF(big.pointSizeF() * 1.3);
    big.setBold(true);
    m_name->setFont(big);
    layout->addWidget(m_name);

    auto* form = new QFormLayout;
    m_state = makeValue(page, "inspector.state");
    m_role = makeValue(page, "inspector.role");
    m_provider = makeValue(page, "inspector.provider");
    m_room = makeValue(page, "inspector.room");
    m_tasks = makeValue(page, "inspector.tasks");
    m_permissions = makeValue(page, "inspector.permissions");
    m_skills = makeValue(page, "inspector.skills");
    form->addRow(tr("State:"), m_state);
    form->addRow(tr("Role:"), m_role);
    form->addRow(tr("Provider:"), m_provider);
    form->addRow(tr("Room:"), m_room);
    form->addRow(tr("Tasks:"), m_tasks);
    form->addRow(tr("Permissions:"), m_permissions);
    form->addRow(tr("Skills:"), m_skills);
    layout->addLayout(form);

    layout->addWidget(new QLabel(tr("Recent output:"), page));
    m_output = new QPlainTextEdit(page);
    m_output->setObjectName(QStringLiteral("inspector.output"));
    m_output->setReadOnly(true);
    m_output->setMaximumBlockCount(core::ActivityMonitor::kOutputLineCap);
    m_output->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_output->setPlaceholderText(tr("Nothing yet."));
    layout->addWidget(m_output, 1);
    m_stack->addWidget(page);
}

void AgentInspector::setSources(core::Workspace* workspace, core::ActivityMonitor* monitor)
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    m_workspace = workspace;
    m_monitor = monitor;

    if (m_workspace) {
        m_connections << connect(m_workspace, &Workspace::changed, this, &AgentInspector::refresh);
        m_connections << connect(m_workspace, &Workspace::entityRemoved, this,
            [this](Workspace::EntityKind kind, const QString& id) {
                if (kind == Workspace::EntityKind::Agent && id == m_agentId)
                    showAgent(QString());
            });
    }
    if (m_monitor) {
        m_connections << connect(
            m_monitor, &core::ActivityMonitor::stateChanged, this, [this](const QString& id) {
                if (id == m_agentId)
                    refresh();
            });
        m_connections << connect(m_monitor, &core::ActivityMonitor::outputAppended, this,
            [this](const QString& id, const QString& text) {
                if (id == m_agentId)
                    m_output->appendPlainText(text);
            });
        m_connections << connect(m_monitor, &core::ActivityMonitor::cleared, this, [this] {
            reloadOutput();
            refresh();
        });
    }
    showAgent(QString());
}

void AgentInspector::showAgent(const QString& agentId)
{
    m_agentId = (m_workspace && m_workspace->agent(agentId)) ? agentId : QString();
    reloadOutput();
    refresh();
}

void AgentInspector::reloadOutput()
{
    m_output->clear();
    if (m_monitor && !m_agentId.isEmpty()) {
        const QStringList lines = m_monitor->activity(m_agentId).recentOutput;
        if (!lines.isEmpty())
            m_output->setPlainText(lines.join(QLatin1Char('\n')));
    }
}

void AgentInspector::refresh()
{
    const core::Agent* agent = m_workspace ? m_workspace->agent(m_agentId) : nullptr;
    if (!agent) {
        m_stack->setCurrentIndex(0);
        return;
    }
    m_stack->setCurrentIndex(1);

    m_name->setText(agent->name);

    const core::AgentActivity activity
        = m_monitor ? m_monitor->activity(agent->id) : core::AgentActivity {};
    m_state->setText(activity.detail.isEmpty()
            ? core::displayName(activity.state)
            : tr("%1 — %2").arg(core::displayName(activity.state), activity.detail));

    const core::Role* role = m_workspace->role(agent->roleId);
    m_role->setText(role ? role->name : agent->roleId);

    m_provider->setText(agent->provider.providerId.isEmpty() ? tr("not set")
            : agent->provider.model.isEmpty()
            ? tr("%1 (default model)").arg(agent->provider.providerId)
            : tr("%1 · %2").arg(agent->provider.providerId, agent->provider.model));

    const core::Room* room = m_workspace->room(agent->roomId);
    m_room->setText(room ? room->name : agent->roomId);

    QStringList tasks;
    for (const core::Task& task : m_workspace->tasks()) {
        if (task.assigneeId == agent->id)
            tasks << tr("%1 (%2)").arg(task.title, core::nameOf(task.status));
    }
    m_tasks->setText(listOrNone(tasks));

    const core::PermissionProfile& p = agent->permissions;
    m_permissions->setText(tr("Paths: %1\nCommands: %2\nHosts: %3\nGit: %4\nSpend limit: $%5")
                               .arg(listOrNone(p.allowedPaths), listOrNone(p.allowedCommands),
                                   listOrNone(p.allowedHosts), listOrNone(p.gitActions))
                               .arg(p.spendLimitUsd, 0, 'f', 2));

    m_skills->setText(listOrNone(agent->skillTags));
}

} // namespace thunderhead::gui
