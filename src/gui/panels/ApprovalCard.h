#pragma once

#include <QFrame>
#include <QPointer>

#include <functional>

class QHBoxLayout;
class QLabel;

namespace thunderhead::core {
class ApprovalQueue;
}

namespace thunderhead::gui {

// One approval request: who asks, what for, why, and Approve / Always Allow
// (when the permission can be remembered) / Deny. Used by the Approvals
// panel and inline in the Thunderhead chat. Once decided, the buttons give
// way to the outcome.
class ApprovalCard : public QFrame {
    Q_OBJECT
public:
    using NameOf = std::function<QString(const QString& agentId)>;

    ApprovalCard(core::ApprovalQueue* queue, const QString& requestId, NameOf nameOf,
        QWidget* parent = nullptr);

    QString requestId() const { return m_requestId; }

private:
    void refresh();

    QPointer<core::ApprovalQueue> m_queue;
    QString m_requestId;
    QWidget* m_buttons = nullptr;
    QLabel* m_outcome = nullptr;
};

} // namespace thunderhead::gui
