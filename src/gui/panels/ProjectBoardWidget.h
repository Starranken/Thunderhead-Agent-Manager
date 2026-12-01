#pragma once

#include "core/model/Entities.h"

#include <QPointer>
#include <QWidget>

#include <array>

class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;

namespace thunderhead::core {
class RuntimeManager;
class Workspace;
} // namespace thunderhead::core

namespace thunderhead::gui {

// The kanban board of one project room: a column per task status. Tasks can
// be added, renamed, moved between columns and assigned from here; in later
// milestones the Thunderhead edits the same board.
class ProjectBoardWidget : public QWidget {
    Q_OBJECT
public:
    explicit ProjectBoardWidget(QWidget* parent = nullptr);

    void setWorkspace(core::Workspace* workspace);
    // Enables Run / Stop on cards. May be null.
    void setRuntime(core::RuntimeManager* runtime);
    void showRoom(const QString& roomId); // ignored unless it is a project room
    QString roomId() const { return m_roomId; }

    // Number of task cards in a column (for tests and the column headers).
    int cardCount(core::TaskStatus status) const;

private:
    void rebuildRoomList();
    void refreshCards();
    void addTask();
    void editTask(const QString& taskId);
    void showCardMenu(QListWidget* column, const QPoint& pos);
    void setStatus(const QString& taskId, core::TaskStatus status);
    void setAssignee(const QString& taskId, const QString& agentId);

    QPointer<core::Workspace> m_workspace;
    QPointer<core::RuntimeManager> m_runtime;
    QList<QMetaObject::Connection> m_connections;
    QString m_roomId;

    QComboBox* m_roomPicker = nullptr;
    QPushButton* m_addButton = nullptr;
    QLabel* m_emptyHint = nullptr;
    std::array<QLabel*, 6> m_headers {};
    std::array<QListWidget*, 6> m_columns {};
};

} // namespace thunderhead::gui
