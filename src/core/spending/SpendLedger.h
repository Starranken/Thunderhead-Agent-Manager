#pragma once

#include <QDateTime>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QString>

namespace thunderhead::core {

// How a provider is paid for. Recorded with every usage entry so the
// spending view can show dollars for API keys and usage for subscriptions.
enum class BillingKind {
    ApiKey, // pay per use: costUsd is real money
    Subscription, // a flat plan (e.g. Claude Code with a subscription): no per-call cost
    Local, // runs on this machine (Ollama, PolyStrata): free
};

QString nameOf(BillingKind billing);
bool fromName(const QString& name, BillingKind* out);
QString displayName(BillingKind billing);

// One model call (or other metered use), as reported by a provider.
struct UsageRecord {
    QDateTime at; // UTC; defaults to now when recorded
    QString providerId;
    QString agentId; // or "thunderhead"
    QString roomId; // the project it was for; may be empty
    QString model;
    BillingKind billing = BillingKind::ApiKey;
    int requests = 1;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    double costUsd = 0.0;
    QString note;
};

struct UsageTotals {
    QString key; // provider, agent or room id; empty for an overall total
    int requests = 0;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    double costUsd = 0.0;
};

// One agent's run on one task, start to finish: how a model did.
struct RunRecord {
    QDateTime at; // UTC, when it ended; defaults to now
    QString agentId;
    QString providerId;
    QString model;
    QString roleId;
    QString roomId;
    QString taskId;
    QString outcome; // "completed", "blocked", "failed" or "stopped"
    int turns = 0;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    double costUsd = 0.0;
    int seconds = 0;
};

// How runs went, grouped by model (or by agent).
struct RunStats {
    QString providerId; // by model: the provider; by agent: empty
    QString key; // the model, or the agent id
    int runs = 0;
    int completed = 0;
    int blocked = 0;
    int failed = 0;
    int stopped = 0;
    double costUsd = 0.0;
    qint64 turns = 0;
    qint64 seconds = 0;
};

// The central record of usage and spending for one workspace, in SQLite
// (<workspace>/ledger.sqlite). Costs are stored as whole micro-dollars so
// totals add up exactly.
class SpendLedger : public QObject {
    Q_OBJECT
public:
    explicit SpendLedger(QObject* parent = nullptr);
    ~SpendLedger() override;

    // Opens (creating if needed) the ledger file. ":memory:" gives a private
    // in-memory ledger, for tests.
    bool open(const QString& path, QString* error = nullptr);
    void close();
    bool isOpen() const;
    QString path() const { return m_path; }

    bool record(const UsageRecord& usage, QString* error = nullptr);

    // Everything since `since` (UTC; invalid = all time).
    UsageTotals total(const QDateTime& since = {}) const;
    QList<UsageTotals> byProvider(const QDateTime& since = {}) const;
    QList<UsageTotals> byAgent(const QDateTime& since = {}) const;
    QList<UsageTotals> byRoom(const QDateTime& since = {}) const;
    QList<UsageTotals> byBilling(const QDateTime& since = {}) const; // key: nameOf(BillingKind)
    QList<UsageRecord> recent(int limit = 100) const; // newest first

    // Money an agent has spent since local midnight (used for daily limits).
    double spentTodayUsd(const QString& agentId) const;
    // Money spent through a provider since local midnight (its daily budget).
    double spentTodayByProviderUsd(const QString& providerId) const;

    // Runs: what each model and agent achieved, for choosing who does what.
    bool recordRun(const RunRecord& run, QString* error = nullptr);
    QList<RunStats> runStatsByModel() const;
    QList<RunStats> runStatsByAgent() const;
    QList<RunRecord> recentRuns(int limit = 50) const; // newest first
    static QDateTime startOfTodayUtc();

signals:
    void recorded(const thunderhead::core::UsageRecord& usage);

private:
    QList<UsageTotals> grouped(const char* column, const QDateTime& since) const;

    QString m_connectionName;
    QString m_path;
};

} // namespace thunderhead::core

Q_DECLARE_METATYPE(thunderhead::core::UsageRecord)
