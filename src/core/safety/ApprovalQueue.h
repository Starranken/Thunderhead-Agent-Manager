#pragma once

#include "core/safety/Action.h"

#include <QDateTime>
#include <QList>
#include <QObject>

namespace thunderhead::core {

struct ApprovalRequest {
    enum class Status { Pending, Approved, Denied, Cancelled };

    QString id;
    ActionRequest action;
    QString reason; // from the enforcer: why approval is needed
    Status status = Status::Pending;
    bool rememberGrant = false; // approved with "always allow"
    QString note; // the user's note, or why it was cancelled
    QDateTime requestedAt; // UTC
    QDateTime decidedAt; // UTC; invalid while pending
};

// Requests waiting for the user's decision. Whoever submits a request (an
// agent runtime, the Thunderhead controller) waits for decided() with its id
// before going ahead; nothing is approved by default, and pending requests
// never expire on their own.
//
// Runtime only. Decided requests are kept as a short history for the panel.
class ApprovalQueue : public QObject {
    Q_OBJECT
public:
    static constexpr int kHistoryCap = 200;

    explicit ApprovalQueue(QObject* parent = nullptr);

    // Returns the new request's id.
    QString submit(const ActionRequest& action, const QString& reason);

    // Each returns false if the id is unknown or no longer pending.
    // `remember` asks for the permission to be added to the agent's profile
    // (handled by whoever listens; see PermissionEnforcer::grant()).
    bool approve(const QString& id, bool remember = false, const QString& note = {});
    bool deny(const QString& id, const QString& note = {});
    bool cancel(const QString& id, const QString& why = {});
    // Cancels every pending request from one agent (e.g. it was removed or stopped).
    int cancelAllFrom(const QString& agentId, const QString& why = {});

    QList<ApprovalRequest> pending() const;
    QList<ApprovalRequest> history() const; // newest first
    const ApprovalRequest* request(const QString& id) const;
    int pendingCount() const;

    void clear(); // drops everything (e.g. another workspace opened)

signals:
    void submitted(const QString& id);
    void decided(const QString& id, bool approved);
    void countChanged(int pending);

private:
    bool finish(
        const QString& id, ApprovalRequest::Status status, bool remember, const QString& note);

    QList<ApprovalRequest> m_pending; // oldest first
    QList<ApprovalRequest> m_history; // newest first
};

} // namespace thunderhead::core
