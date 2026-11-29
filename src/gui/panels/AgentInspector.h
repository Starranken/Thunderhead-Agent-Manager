#pragma once

#include <QPointer>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QStackedWidget;

namespace thunderhead::core {
class ActivityMonitor;
class Workspace;
} // namespace thunderhead::core

namespace thunderhead::gui {

// Everything about one agent, live: role, provider, room, state, tasks,
// permissions and recent output. For maintenance and troubleshooting.
class AgentInspector : public QWidget {
    Q_OBJECT
public:
    explicit AgentInspector(QWidget* parent = nullptr);

    void setSources(core::Workspace* workspace, core::ActivityMonitor* monitor);
    void showAgent(const QString& agentId); // empty shows "no agent selected"
    QString agentId() const { return m_agentId; }

private:
    void refresh();
    void reloadOutput();

    QPointer<core::Workspace> m_workspace;
    QPointer<core::ActivityMonitor> m_monitor;
    QList<QMetaObject::Connection> m_connections;
    QString m_agentId;

    QStackedWidget* m_stack = nullptr;
    QLabel* m_name = nullptr;
    QLabel* m_role = nullptr;
    QLabel* m_provider = nullptr;
    QLabel* m_room = nullptr;
    QLabel* m_state = nullptr;
    QLabel* m_tasks = nullptr;
    QLabel* m_permissions = nullptr;
    QLabel* m_skills = nullptr;
    QPlainTextEdit* m_output = nullptr;
};

} // namespace thunderhead::gui
