#include "gui/panels/ApprovalCard.h"

#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace thunderhead::gui {

using core::ApprovalRequest;

ApprovalCard::ApprovalCard(
    core::ApprovalQueue* queue, const QString& requestId, NameOf nameOf, QWidget* parent)
    : QFrame(parent)
    , m_queue(queue)
    , m_requestId(requestId)
{
    setObjectName(QStringLiteral("approvals.card"));
    setFrameShape(QFrame::StyledPanel);
    auto* layout = new QVBoxLayout(this);

    const ApprovalRequest* request = m_queue ? m_queue->request(requestId) : nullptr;
    if (!request) {
        auto* gone = new QLabel(tr("This approval request is no longer open."), this);
        gone->setEnabled(false);
        layout->addWidget(gone);
        return;
    }
    const QString who = nameOf ? nameOf(request->action.agentId) : request->action.agentId;
    auto* title = new QLabel(
        QStringLiteral("<b>%1</b> · %2")
            .arg(who.toHtmlEscaped(), core::displayName(request->action.kind).toHtmlEscaped()),
        this);
    title->setWordWrap(true);
    auto* what = new QLabel(request->action.describe(), this);
    what->setWordWrap(true);
    what->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(title);
    layout->addWidget(what);
    if (!request->reason.isEmpty()) {
        auto* why = new QLabel(request->reason, this);
        why->setWordWrap(true);
        why->setEnabled(false);
        layout->addWidget(why);
    }

    m_buttons = new QWidget(this);
    auto* buttons = new QHBoxLayout(m_buttons);
    buttons->setContentsMargins(0, 0, 0, 0);
    auto* approve = new QPushButton(tr("Approve"), m_buttons);
    approve->setObjectName(QStringLiteral("approvals.approve"));
    auto* deny = new QPushButton(tr("Deny"), m_buttons);
    deny->setObjectName(QStringLiteral("approvals.deny"));
    buttons->addWidget(approve);

    // "Always allow" only where the permission can be added to the profile.
    core::PermissionProfile probe;
    if (core::PermissionEnforcer::grant(probe, request->action)) {
        auto* always = new QPushButton(tr("Always Allow"), m_buttons);
        always->setObjectName(QStringLiteral("approvals.always"));
        always->setToolTip(
            tr("Approve, and add this to %1's permissions so it is not asked again.").arg(who));
        buttons->addWidget(always);
        connect(always, &QPushButton::clicked, this, [this] {
            if (m_queue)
                m_queue->approve(m_requestId, true);
        });
    }
    buttons->addStretch(1);
    buttons->addWidget(deny);
    layout->addWidget(m_buttons);

    m_outcome = new QLabel(this);
    m_outcome->setObjectName(QStringLiteral("approvals.outcome"));
    m_outcome->hide();
    layout->addWidget(m_outcome);

    connect(approve, &QPushButton::clicked, this, [this] {
        if (m_queue)
            m_queue->approve(m_requestId);
    });
    connect(deny, &QPushButton::clicked, this, [this] {
        if (m_queue)
            m_queue->deny(m_requestId);
    });
    connect(m_queue, &core::ApprovalQueue::decided, this, [this](const QString& id) {
        if (id == m_requestId)
            refresh();
    });
    refresh();
}

void ApprovalCard::refresh()
{
    const ApprovalRequest* request = m_queue ? m_queue->request(m_requestId) : nullptr;
    if (!m_buttons || !request || request->status == ApprovalRequest::Status::Pending)
        return;
    m_buttons->hide();
    QString outcome;
    switch (request->status) {
    case ApprovalRequest::Status::Approved:
        outcome = request->rememberGrant ? tr("✓ Always allowed") : tr("✓ Approved");
        break;
    case ApprovalRequest::Status::Denied:
        outcome = tr("✗ Denied");
        break;
    case ApprovalRequest::Status::Cancelled:
        outcome = tr("– Cancelled");
        break;
    case ApprovalRequest::Status::Pending:
        break;
    }
    if (!request->note.isEmpty())
        outcome += QStringLiteral(" — ") + request->note;
    m_outcome->setText(outcome);
    m_outcome->show();
}

} // namespace thunderhead::gui
