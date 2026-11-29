#include "core/safety/ApprovalQueue.h"

#include "core/model/Entities.h"

namespace thunderhead::core {

ApprovalQueue::ApprovalQueue(QObject* parent)
    : QObject(parent)
{
}

QString ApprovalQueue::submit(const ActionRequest& action, const QString& reason)
{
    ApprovalRequest request;
    request.id = newId();
    request.action = action;
    request.reason = reason;
    request.requestedAt = QDateTime::currentDateTimeUtc();
    m_pending.append(request);
    emit submitted(request.id);
    emit countChanged(pendingCount());
    return request.id;
}

bool ApprovalQueue::approve(const QString& id, bool remember, const QString& note)
{
    return finish(id, ApprovalRequest::Status::Approved, remember, note);
}

bool ApprovalQueue::deny(const QString& id, const QString& note)
{
    return finish(id, ApprovalRequest::Status::Denied, false, note);
}

bool ApprovalQueue::cancel(const QString& id, const QString& why)
{
    return finish(id, ApprovalRequest::Status::Cancelled, false, why);
}

int ApprovalQueue::cancelAllFrom(const QString& agentId, const QString& why)
{
    QStringList ids;
    for (const ApprovalRequest& r : std::as_const(m_pending)) {
        if (r.action.agentId == agentId)
            ids << r.id;
    }
    for (const QString& id : std::as_const(ids))
        cancel(id, why);
    return static_cast<int>(ids.size());
}

bool ApprovalQueue::finish(
    const QString& id, ApprovalRequest::Status status, bool remember, const QString& note)
{
    for (qsizetype i = 0; i < m_pending.size(); ++i) {
        if (m_pending.at(i).id != id)
            continue;
        ApprovalRequest request = m_pending.takeAt(i);
        request.status = status;
        request.rememberGrant = remember && status == ApprovalRequest::Status::Approved;
        request.note = note;
        request.decidedAt = QDateTime::currentDateTimeUtc();
        m_history.prepend(request);
        if (m_history.size() > kHistoryCap)
            m_history.resize(kHistoryCap);
        emit decided(id, status == ApprovalRequest::Status::Approved);
        emit countChanged(pendingCount());
        return true;
    }
    return false;
}

QList<ApprovalRequest> ApprovalQueue::pending() const
{
    return m_pending;
}

QList<ApprovalRequest> ApprovalQueue::history() const
{
    return m_history;
}

const ApprovalRequest* ApprovalQueue::request(const QString& id) const
{
    for (const ApprovalRequest& r : m_pending) {
        if (r.id == id)
            return &r;
    }
    for (const ApprovalRequest& r : m_history) {
        if (r.id == id)
            return &r;
    }
    return nullptr;
}

int ApprovalQueue::pendingCount() const
{
    return static_cast<int>(m_pending.size());
}

void ApprovalQueue::clear()
{
    // Anyone waiting is told no, so nothing hangs on a request that vanished.
    QStringList ids;
    for (const ApprovalRequest& r : std::as_const(m_pending))
        ids << r.id;
    for (const QString& id : std::as_const(ids))
        cancel(id, tr("The workspace was closed."));
    m_history.clear();
    emit countChanged(0);
}

} // namespace thunderhead::core
