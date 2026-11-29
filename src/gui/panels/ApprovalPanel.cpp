#include "gui/panels/ApprovalPanel.h"

#include "core/model/Workspace.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QVBoxLayout>

namespace thunderhead::gui {

using core::ApprovalRequest;

ApprovalPanel::ApprovalPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("approvalPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* splitter = new QSplitter(Qt::Vertical, this);
    layout->addWidget(splitter);

    auto* scroll = new QScrollArea(splitter);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // cards wrap instead
    m_cards = new QWidget(scroll);
    m_cardLayout = new QVBoxLayout(m_cards);
    m_empty = new QLabel(tr("Nothing is waiting for you."), m_cards);
    m_empty->setObjectName(QStringLiteral("approvals.empty"));
    m_empty->setEnabled(false);
    m_empty->setAlignment(Qt::AlignCenter);
    m_cardLayout->addWidget(m_empty);
    m_cardLayout->addStretch(1);
    scroll->setWidget(m_cards);
    splitter->addWidget(scroll);

    auto* historyBox = new QWidget(splitter);
    auto* historyLayout = new QVBoxLayout(historyBox);
    historyLayout->setContentsMargins(6, 0, 6, 6);
    historyLayout->addWidget(new QLabel(tr("Recent decisions:"), historyBox));
    m_history = new QListWidget(historyBox);
    m_history->setObjectName(QStringLiteral("approvals.history"));
    historyLayout->addWidget(m_history);
    splitter->addWidget(historyBox);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({ 3000, 1000 }); // cards get most of the height
}

void ApprovalPanel::setSources(core::ApprovalQueue* queue, core::Workspace* workspace)
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    m_queue = queue;
    m_workspace = workspace;
    if (m_queue) {
        m_connections << connect(
            m_queue, &core::ApprovalQueue::submitted, this, &ApprovalPanel::rebuild);
        m_connections << connect(
            m_queue, &core::ApprovalQueue::decided, this, &ApprovalPanel::rebuild);
        m_connections << connect(
            m_queue, &core::ApprovalQueue::countChanged, this, &ApprovalPanel::pendingCountChanged);
    }
    rebuild();
}

int ApprovalPanel::cardCount() const
{
    return static_cast<int>(
        m_cards->findChildren<QFrame*>(QStringLiteral("approvals.card")).size());
}

QString ApprovalPanel::agentName(const QString& agentId) const
{
    if (agentId == core::Workspace::thunderheadRoomId())
        return tr("The Thunderhead");
    const core::Agent* agent = m_workspace ? m_workspace->agent(agentId) : nullptr;
    return agent ? agent->name : agentId;
}

void ApprovalPanel::rebuild()
{
    // Cards: remove the old ones (keep the "nothing waiting" label and stretch).
    for (QFrame* card : m_cards->findChildren<QFrame*>(QStringLiteral("approvals.card"))) {
        m_cardLayout->removeWidget(card);
        card->hide(); // gone at once; deleted once its button's click handler returns
        card->deleteLater();
        card->setObjectName(QString()); // not counted while waiting for deletion
    }
    const QList<ApprovalRequest> pending = m_queue ? m_queue->pending() : QList<ApprovalRequest>();
    for (int i = 0; i < pending.size(); ++i)
        m_cardLayout->insertWidget(i + 1, makeCard(pending.at(i).id));
    m_empty->setVisible(pending.isEmpty());

    m_history->clear();
    if (!m_queue)
        return;
    for (const ApprovalRequest& r : m_queue->history()) {
        QString mark;
        QString outcome;
        switch (r.status) {
        case ApprovalRequest::Status::Approved:
            mark = QStringLiteral("✓");
            outcome = r.rememberGrant ? tr("always allowed") : tr("approved");
            break;
        case ApprovalRequest::Status::Denied:
            mark = QStringLiteral("✗");
            outcome = tr("denied");
            break;
        case ApprovalRequest::Status::Cancelled:
            mark = QStringLiteral("–");
            outcome = tr("cancelled");
            break;
        case ApprovalRequest::Status::Pending:
            continue;
        }
        auto* item = new QListWidgetItem(
            tr("%1 %2: %3 — %4 at %5")
                .arg(mark, agentName(r.action.agentId), r.action.describe(), outcome,
                    r.decidedAt.toLocalTime().toString(QStringLiteral("HH:mm"))));
        item->setToolTip(r.note.isEmpty() ? r.reason : r.reason + QLatin1Char('\n') + r.note);
        m_history->addItem(item);
    }
}

QWidget* ApprovalPanel::makeCard(const QString& requestId)
{
    const ApprovalRequest* request = m_queue->request(requestId);
    auto* card = new QFrame(m_cards);
    card->setObjectName(QStringLiteral("approvals.card"));
    card->setFrameShape(QFrame::StyledPanel);
    auto* layout = new QVBoxLayout(card);

    auto* title = new QLabel(QStringLiteral("<b>%1</b> · %2")
                                 .arg(agentName(request->action.agentId).toHtmlEscaped(),
                                     core::displayName(request->action.kind).toHtmlEscaped()),
        card);
    title->setWordWrap(true);
    auto* what = new QLabel(request->action.describe(), card);
    what->setWordWrap(true);
    what->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* why = new QLabel(request->reason, card);
    why->setWordWrap(true);
    why->setEnabled(false);
    layout->addWidget(title);
    layout->addWidget(what);
    layout->addWidget(why);

    auto* buttons = new QHBoxLayout;
    auto* approve = new QPushButton(tr("Approve"), card);
    approve->setObjectName(QStringLiteral("approvals.approve"));
    auto* deny = new QPushButton(tr("Deny"), card);
    deny->setObjectName(QStringLiteral("approvals.deny"));
    buttons->addWidget(approve);

    // "Always allow" only where the permission can be added to the profile.
    core::PermissionProfile probe;
    if (core::PermissionEnforcer::grant(probe, request->action)) {
        auto* always = new QPushButton(tr("Always Allow"), card);
        always->setObjectName(QStringLiteral("approvals.always"));
        always->setToolTip(tr("Approve, and add this to %1's permissions so it is not asked again.")
                               .arg(agentName(request->action.agentId)));
        buttons->addWidget(always);
        connect(always, &QPushButton::clicked, this, [this, requestId] {
            if (m_queue)
                m_queue->approve(requestId, true);
        });
    }
    buttons->addStretch(1);
    buttons->addWidget(deny);
    layout->addLayout(buttons);

    connect(approve, &QPushButton::clicked, this, [this, requestId] {
        if (m_queue)
            m_queue->approve(requestId);
    });
    connect(deny, &QPushButton::clicked, this, [this, requestId] {
        if (m_queue)
            m_queue->deny(requestId);
    });
    return card;
}

} // namespace thunderhead::gui
