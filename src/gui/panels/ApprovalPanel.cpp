#include "gui/panels/ApprovalPanel.h"

#include "core/model/Workspace.h"
#include "core/safety/ApprovalQueue.h"
#include "gui/panels/ApprovalCard.h"

#include <QFrame>
#include <QLabel>
#include <QListWidget>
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
    return new ApprovalCard(
        m_queue, requestId, [this](const QString& agentId) { return agentName(agentId); }, m_cards);
}

} // namespace thunderhead::gui
