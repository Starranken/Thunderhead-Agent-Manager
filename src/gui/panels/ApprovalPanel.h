#pragma once

#include <QPointer>
#include <QWidget>

class QLabel;
class QListWidget;
class QVBoxLayout;

namespace thunderhead::core {
class ApprovalQueue;
class Workspace;
} // namespace thunderhead::core

namespace thunderhead::gui {

// Requests waiting for the user: one card per request with Approve, Always
// Allow (when the permission can be remembered) and Deny, and a short history
// of recent decisions underneath.
class ApprovalPanel : public QWidget {
    Q_OBJECT
public:
    explicit ApprovalPanel(QWidget* parent = nullptr);

    void setSources(core::ApprovalQueue* queue, core::Workspace* workspace);
    int cardCount() const;

signals:
    void pendingCountChanged(int count);

private:
    void rebuild();
    QWidget* makeCard(const QString& requestId);
    QString agentName(const QString& agentId) const;

    QPointer<core::ApprovalQueue> m_queue;
    QPointer<core::Workspace> m_workspace;
    QList<QMetaObject::Connection> m_connections;

    QWidget* m_cards = nullptr;
    QVBoxLayout* m_cardLayout = nullptr;
    QLabel* m_empty = nullptr;
    QListWidget* m_history = nullptr;
};

} // namespace thunderhead::gui
