#include "core/spending/SpendLedger.h"

#include "core/model/Entities.h"

#include <QCoreApplication>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <cmath>

namespace thunderhead::core {

namespace {

constexpr int kSchemaVersion = 1;

QString tr(const char* text)
{
    return QCoreApplication::translate("SpendLedger", text);
}

qint64 toMicros(double usd)
{
    return static_cast<qint64>(std::llround(usd * 1'000'000.0));
}

double fromMicros(qint64 micros)
{
    return static_cast<double>(micros) / 1'000'000.0;
}

// A null QString binds as SQL NULL; the text columns are NOT NULL.
QString text(const QString& value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

QString timestamp(const QDateTime& when)
{
    // Fixed-width ISO 8601 in UTC sorts correctly as text.
    return when.toUTC().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.zzzZ"));
}

} // namespace

QString nameOf(BillingKind billing)
{
    switch (billing) {
    case BillingKind::ApiKey:
        return QStringLiteral("api_key");
    case BillingKind::Subscription:
        return QStringLiteral("subscription");
    case BillingKind::Local:
        return QStringLiteral("local");
    }
    return {};
}

bool fromName(const QString& name, BillingKind* out)
{
    for (BillingKind b : { BillingKind::ApiKey, BillingKind::Subscription, BillingKind::Local }) {
        if (nameOf(b) == name) {
            *out = b;
            return true;
        }
    }
    return false;
}

QString displayName(BillingKind billing)
{
    switch (billing) {
    case BillingKind::ApiKey:
        return tr("API key (pay per use)");
    case BillingKind::Subscription:
        return tr("Subscription");
    case BillingKind::Local:
        return tr("Local (free)");
    }
    return {};
}

SpendLedger::SpendLedger(QObject* parent)
    : QObject(parent)
    , m_connectionName(QStringLiteral("thunderhead-ledger-") + newId())
{
}

SpendLedger::~SpendLedger()
{
    close();
}

bool SpendLedger::open(const QString& path, QString* error)
{
    close();
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
        db.setDatabaseName(path);
        if (!db.open()) {
            if (error)
                *error
                    = tr("Cannot open the spending ledger %1: %2").arg(path, db.lastError().text());
            db = QSqlDatabase();
            QSqlDatabase::removeDatabase(m_connectionName);
            return false;
        }

        QSqlQuery q(db);
        const QStringList setup = {
            QStringLiteral("PRAGMA journal_mode=WAL"),
            QStringLiteral("CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT)"),
            QStringLiteral("CREATE TABLE IF NOT EXISTS usage ("
                           " id INTEGER PRIMARY KEY AUTOINCREMENT,"
                           " at TEXT NOT NULL,"
                           " provider TEXT NOT NULL,"
                           " agent TEXT NOT NULL DEFAULT '',"
                           " room TEXT NOT NULL DEFAULT '',"
                           " model TEXT NOT NULL DEFAULT '',"
                           " billing TEXT NOT NULL,"
                           " requests INTEGER NOT NULL DEFAULT 1,"
                           " input_tokens INTEGER NOT NULL DEFAULT 0,"
                           " output_tokens INTEGER NOT NULL DEFAULT 0,"
                           " cost_micros INTEGER NOT NULL DEFAULT 0,"
                           " note TEXT NOT NULL DEFAULT '')"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS usage_at ON usage(at)"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS usage_agent_at ON usage(agent, at)"),
        };
        for (const QString& sql : setup) {
            if (!q.exec(sql) && !sql.startsWith(QLatin1String("PRAGMA"))) {
                if (error)
                    *error = tr("Cannot prepare the spending ledger: %1").arg(q.lastError().text());
                q = QSqlQuery();
                db.close();
                db = QSqlDatabase();
                QSqlDatabase::removeDatabase(m_connectionName);
                return false;
            }
        }

        q.exec(QStringLiteral("SELECT value FROM meta WHERE key = 'schema_version'"));
        const int version = q.next() ? q.value(0).toInt() : 0;
        if (version > kSchemaVersion) {
            if (error)
                *error = tr("The spending ledger was written by a newer version of Thunderhead.");
            q = QSqlQuery();
            db.close();
            db = QSqlDatabase();
            QSqlDatabase::removeDatabase(m_connectionName);
            return false;
        }
        q.prepare(QStringLiteral(
            "INSERT OR REPLACE INTO meta (key, value) VALUES ('schema_version', ?)"));
        q.addBindValue(kSchemaVersion);
        q.exec();
    }
    m_path = path;
    return true;
}

void SpendLedger::close()
{
    if (!QSqlDatabase::contains(m_connectionName))
        return;
    {
        QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
        db.close();
    }
    QSqlDatabase::removeDatabase(m_connectionName);
    m_path.clear();
}

bool SpendLedger::isOpen() const
{
    return QSqlDatabase::contains(m_connectionName)
        && QSqlDatabase::database(m_connectionName, false).isOpen();
}

bool SpendLedger::record(const UsageRecord& input, QString* error)
{
    if (!isOpen()) {
        if (error)
            *error = tr("The spending ledger is not open.");
        return false;
    }
    if (input.providerId.isEmpty() || !(input.costUsd >= 0.0) || input.requests < 0
        || input.inputTokens < 0 || input.outputTokens < 0) {
        if (error)
            *error = tr("Invalid usage record.");
        return false;
    }
    UsageRecord usage = input;
    if (!usage.at.isValid())
        usage.at = QDateTime::currentDateTimeUtc();

    QSqlQuery q(QSqlDatabase::database(m_connectionName));
    q.prepare(QStringLiteral(
        "INSERT INTO usage (at, provider, agent, room, model, billing, requests, input_tokens,"
        " output_tokens, cost_micros, note) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    q.addBindValue(timestamp(usage.at));
    q.addBindValue(text(usage.providerId));
    q.addBindValue(text(usage.agentId));
    q.addBindValue(text(usage.roomId));
    q.addBindValue(text(usage.model));
    q.addBindValue(nameOf(usage.billing));
    q.addBindValue(usage.requests);
    q.addBindValue(usage.inputTokens);
    q.addBindValue(usage.outputTokens);
    q.addBindValue(toMicros(usage.costUsd));
    q.addBindValue(text(usage.note));
    if (!q.exec()) {
        if (error)
            *error = tr("Cannot record usage: %1").arg(q.lastError().text());
        return false;
    }
    emit recorded(usage);
    return true;
}

UsageTotals SpendLedger::total(const QDateTime& since) const
{
    UsageTotals totals;
    if (!isOpen())
        return totals;
    QSqlQuery q(QSqlDatabase::database(m_connectionName));
    q.prepare(QStringLiteral("SELECT COALESCE(SUM(requests),0), COALESCE(SUM(input_tokens),0),"
                             " COALESCE(SUM(output_tokens),0), COALESCE(SUM(cost_micros),0)"
                             " FROM usage WHERE at >= ?"));
    q.addBindValue(since.isValid() ? timestamp(since) : QStringLiteral(""));
    if (q.exec() && q.next()) {
        totals.requests = q.value(0).toInt();
        totals.inputTokens = q.value(1).toLongLong();
        totals.outputTokens = q.value(2).toLongLong();
        totals.costUsd = fromMicros(q.value(3).toLongLong());
    }
    return totals;
}

QList<UsageTotals> SpendLedger::grouped(const char* column, const QDateTime& since) const
{
    QList<UsageTotals> result;
    if (!isOpen())
        return result;
    // `column` is one of our own constants, never user input.
    const QString sql = QStringLiteral(
        "SELECT %1, SUM(requests), SUM(input_tokens), SUM(output_tokens), SUM(cost_micros)"
        " FROM usage WHERE at >= ? GROUP BY %1 ORDER BY SUM(cost_micros) DESC, SUM(requests) DESC, "
        "%1")
                            .arg(QLatin1String(column));
    QSqlQuery q(QSqlDatabase::database(m_connectionName));
    q.prepare(sql);
    q.addBindValue(since.isValid() ? timestamp(since) : QStringLiteral(""));
    if (!q.exec())
        return result;
    while (q.next()) {
        UsageTotals t;
        t.key = q.value(0).toString();
        t.requests = q.value(1).toInt();
        t.inputTokens = q.value(2).toLongLong();
        t.outputTokens = q.value(3).toLongLong();
        t.costUsd = fromMicros(q.value(4).toLongLong());
        result << t;
    }
    return result;
}

QList<UsageTotals> SpendLedger::byProvider(const QDateTime& since) const
{
    return grouped("provider", since);
}

QList<UsageTotals> SpendLedger::byAgent(const QDateTime& since) const
{
    return grouped("agent", since);
}

QList<UsageTotals> SpendLedger::byRoom(const QDateTime& since) const
{
    return grouped("room", since);
}

QList<UsageTotals> SpendLedger::byBilling(const QDateTime& since) const
{
    return grouped("billing", since);
}

QList<UsageRecord> SpendLedger::recent(int limit) const
{
    QList<UsageRecord> result;
    if (!isOpen())
        return result;
    QSqlQuery q(QSqlDatabase::database(m_connectionName));
    q.prepare(QStringLiteral("SELECT at, provider, agent, room, model, billing, requests,"
                             " input_tokens, output_tokens, cost_micros, note"
                             " FROM usage ORDER BY id DESC LIMIT ?"));
    q.addBindValue(limit);
    if (!q.exec())
        return result;
    while (q.next()) {
        UsageRecord r;
        r.at = QDateTime::fromString(q.value(0).toString(), Qt::ISODateWithMs).toUTC();
        r.providerId = q.value(1).toString();
        r.agentId = q.value(2).toString();
        r.roomId = q.value(3).toString();
        r.model = q.value(4).toString();
        fromName(q.value(5).toString(), &r.billing);
        r.requests = q.value(6).toInt();
        r.inputTokens = q.value(7).toLongLong();
        r.outputTokens = q.value(8).toLongLong();
        r.costUsd = fromMicros(q.value(9).toLongLong());
        r.note = q.value(10).toString();
        result << r;
    }
    return result;
}

QDateTime SpendLedger::startOfTodayUtc()
{
    return QDateTime(QDate::currentDate(), QTime(0, 0)).toUTC();
}

double SpendLedger::spentTodayUsd(const QString& agentId) const
{
    if (!isOpen())
        return 0.0;
    QSqlQuery q(QSqlDatabase::database(m_connectionName));
    q.prepare(QStringLiteral(
        "SELECT COALESCE(SUM(cost_micros),0) FROM usage WHERE agent = ? AND at >= ?"));
    q.addBindValue(text(agentId));
    q.addBindValue(timestamp(startOfTodayUtc()));
    if (q.exec() && q.next())
        return fromMicros(q.value(0).toLongLong());
    return 0.0;
}

} // namespace thunderhead::core
