// Approval queue, spending ledger, provider registry and secret store.

#include "core/providers/ProviderRegistry.h"
#include "core/safety/ApprovalQueue.h"
#include "core/secrets/SecretStore.h"
#include "core/spending/SpendLedger.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace thunderhead::core;

namespace {

ActionRequest commandFrom(const QString& agent, const QString& program)
{
    ActionRequest a;
    a.agentId = agent;
    a.kind = ActionKind::RunCommand;
    a.program = program;
    return a;
}

UsageRecord usage(const QString& provider, const QString& agent, const QString& room, double cost,
    BillingKind billing = BillingKind::ApiKey, qint64 in = 100, qint64 out = 50)
{
    UsageRecord u;
    u.providerId = provider;
    u.agentId = agent;
    u.roomId = room;
    u.costUsd = cost;
    u.billing = billing;
    u.inputTokens = in;
    u.outputTokens = out;
    return u;
}

} // namespace

class TestSafetyCore : public QObject {
    Q_OBJECT
private slots:
    // ---------------------------------------------------------------- Approvals

    void approveDenyAndHistory()
    {
        ApprovalQueue queue;
        QSignalSpy submitted(&queue, &ApprovalQueue::submitted);
        QSignalSpy decided(&queue, &ApprovalQueue::decided);
        QSignalSpy count(&queue, &ApprovalQueue::countChanged);

        const QString a = queue.submit(commandFrom(QStringLiteral("ada"), QStringLiteral("pytest")),
            QStringLiteral("not on the list"));
        const QString b = queue.submit(commandFrom(QStringLiteral("grace"), QStringLiteral("rm")),
            QStringLiteral("not on the list"));
        QCOMPARE(submitted.size(), 2);
        QCOMPARE(queue.pendingCount(), 2);
        QCOMPARE(queue.pending().first().id, a); // oldest first
        QCOMPARE(queue.request(a)->status, ApprovalRequest::Status::Pending);

        QVERIFY(queue.approve(a, true, QStringLiteral("fine")));
        QVERIFY(!queue.approve(a)); // already decided
        QVERIFY(queue.deny(b));
        QVERIFY(!queue.deny(QStringLiteral("nope")));

        QCOMPARE(decided.size(), 2);
        QCOMPARE(decided.at(0).at(1).toBool(), true);
        QCOMPARE(decided.at(1).at(1).toBool(), false);
        QCOMPARE(queue.pendingCount(), 0);
        QCOMPARE(count.constLast().at(0).toInt(), 0);

        const QList<ApprovalRequest> history = queue.history();
        QCOMPARE(history.size(), 2);
        QCOMPARE(history.at(0).id, b); // newest first
        QCOMPARE(history.at(1).status, ApprovalRequest::Status::Approved);
        QVERIFY(history.at(1).rememberGrant);
        QCOMPARE(history.at(1).note, QStringLiteral("fine"));
        QVERIFY(history.at(1).decidedAt.isValid());
    }

    void cancellingTellsWaiters()
    {
        ApprovalQueue queue;
        QSignalSpy decided(&queue, &ApprovalQueue::decided);
        queue.submit(commandFrom(QStringLiteral("ada"), QStringLiteral("a")), {});
        queue.submit(commandFrom(QStringLiteral("ada"), QStringLiteral("b")), {});
        queue.submit(commandFrom(QStringLiteral("grace"), QStringLiteral("c")), {});
        QCOMPARE(queue.cancelAllFrom(QStringLiteral("ada")), 2);
        QCOMPARE(queue.pendingCount(), 1);

        queue.clear(); // the rest are cancelled too, so nothing waits forever
        QCOMPARE(queue.pendingCount(), 0);
        QCOMPARE(decided.size(), 3);
        for (const auto& args : decided)
            QCOMPARE(args.at(1).toBool(), false);
        QVERIFY(queue.history().isEmpty());
    }

    void historyIsCapped()
    {
        ApprovalQueue queue;
        for (int i = 0; i < ApprovalQueue::kHistoryCap + 20; ++i)
            queue.deny(queue.submit(commandFrom(QStringLiteral("ada"), QString::number(i)), {}));
        QCOMPARE(queue.history().size(), ApprovalQueue::kHistoryCap);
    }

    // ---------------------------------------------------------------- Ledger

    void ledgerTotalsAndBreakdowns()
    {
        SpendLedger ledger;
        QString error;
        QVERIFY2(ledger.open(QStringLiteral(":memory:"), &error), qPrintable(error));
        QSignalSpy recorded(&ledger, &SpendLedger::recorded);

        QVERIFY(ledger.record(
            usage(QStringLiteral("anthropic"), QStringLiteral("ada"), QStringLiteral("r1"), 0.10)));
        QVERIFY(ledger.record(usage(
            QStringLiteral("anthropic"), QStringLiteral("grace"), QStringLiteral("r1"), 0.20)));
        QVERIFY(ledger.record(usage(QStringLiteral("ollama"), QStringLiteral("ada"),
            QStringLiteral("r2"), 0.0, BillingKind::Local, 1000, 500)));
        QVERIFY(ledger.record(usage(QStringLiteral("claude-code"), QStringLiteral("thunderhead"),
            QString(), 0.0, BillingKind::Subscription)));
        QCOMPARE(recorded.size(), 4);

        const UsageTotals all = ledger.total();
        QCOMPARE(all.requests, 4);
        QCOMPARE(all.inputTokens, qint64(1300));
        QCOMPARE(all.outputTokens, qint64(650));
        QCOMPARE(all.costUsd, 0.30); // exact: stored as micro-dollars

        const QList<UsageTotals> providers = ledger.byProvider();
        QCOMPARE(providers.size(), 3);
        QCOMPARE(providers.first().key, QStringLiteral("anthropic")); // most expensive first
        QCOMPARE(providers.first().costUsd, 0.30);
        QCOMPARE(providers.first().requests, 2);

        const QList<UsageTotals> agents = ledger.byAgent();
        QCOMPARE(agents.first().key, QStringLiteral("grace"));
        QCOMPARE(ledger.byRoom().size(), 3); // r1, r2 and "" (the Thunderhead's own use)

        QCOMPARE(ledger.spentTodayUsd(QStringLiteral("ada")), 0.10);
        QCOMPARE(ledger.recent(2).size(), 2);
        QCOMPARE(ledger.recent(1).first().providerId, QStringLiteral("claude-code"));
        QCOMPARE(ledger.recent(1).first().billing, BillingKind::Subscription);
    }

    void ledgerFiltersByTime()
    {
        SpendLedger ledger;
        QVERIFY(ledger.open(QStringLiteral(":memory:")));
        UsageRecord old = usage(QStringLiteral("anthropic"), QStringLiteral("ada"), {}, 5.0);
        old.at = QDateTime::currentDateTimeUtc().addDays(-10);
        QVERIFY(ledger.record(old));
        QVERIFY(ledger.record(usage(QStringLiteral("anthropic"), QStringLiteral("ada"), {}, 1.0)));

        QCOMPARE(ledger.total().costUsd, 6.0);
        QCOMPARE(ledger.total(QDateTime::currentDateTimeUtc().addDays(-7)).costUsd, 1.0);
        QCOMPARE(ledger.spentTodayUsd(QStringLiteral("ada")), 1.0);
    }

    void ledgerRejectsBadRecordsAndPersists()
    {
        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath(QStringLiteral("ledger.sqlite"));
        {
            SpendLedger ledger;
            QVERIFY(!ledger.record(usage(QStringLiteral("x"), {}, {}, 1.0))); // not open
            QVERIFY(ledger.open(path));
            QVERIFY(!ledger.record(usage(QString(), {}, {}, 1.0))); // no provider
            QVERIFY(!ledger.record(usage(QStringLiteral("x"), {}, {}, -1.0))); // negative cost
            QVERIFY(ledger.record(usage(QStringLiteral("x"), QStringLiteral("a"), {}, 2.5)));
        }
        SpendLedger reopened;
        QVERIFY(reopened.open(path));
        QCOMPARE(reopened.total().costUsd, 2.5);
        QCOMPARE(reopened.path(), path);
        reopened.close();
        QVERIFY(!reopened.isOpen());
        QCOMPARE(reopened.total().requests, 0);
    }

    void twoLedgersAreIndependent()
    {
        SpendLedger a, b;
        QVERIFY(a.open(QStringLiteral(":memory:")));
        QVERIFY(b.open(QStringLiteral(":memory:")));
        QVERIFY(a.record(usage(QStringLiteral("x"), {}, {}, 1.0)));
        QCOMPARE(b.total().requests, 0);
    }

    // ---------------------------------------------------------------- Providers

    void defaultProviders()
    {
        const QList<ProviderConfig> defaults = ProviderRegistry::defaults();
        QCOMPARE(defaults.size(), 3);
        ProviderRegistry registry;
        QCOMPARE(
            registry.provider(QStringLiteral("claude-code"))->billing, BillingKind::Subscription);
        QCOMPARE(registry.provider(QStringLiteral("ollama"))->billing, BillingKind::Local);
        QCOMPARE(registry.provider(QStringLiteral("polystrata"))->maxConcurrent, 1);
        QCOMPARE(registry.provider(QStringLiteral("polystrata"))->baseUrl,
            QStringLiteral("http://127.0.0.1:8080/v1"));
        for (const ProviderConfig& p : defaults)
            QVERIFY2(registry.validate(p, false).isEmpty(), qPrintable(p.id));
    }

    void providerValidation()
    {
        ProviderRegistry registry;
        ProviderConfig p;
        p.id = QStringLiteral("openai");
        p.displayName = QStringLiteral("OpenAI");
        p.kind = ProviderKind::OpenAICompatible;
        p.billing = BillingKind::ApiKey;
        p.baseUrl = QStringLiteral("https://api.openai.com/v1");
        QVERIFY(registry.add(p));
        QVERIFY(!registry.add(p)); // duplicate id

        ProviderConfig bad = p;
        bad.id = QStringLiteral("bad");
        bad.baseUrl = QStringLiteral("http://api.example.com/v1"); // API key over plain http
        QVERIFY(!registry.validate(bad, true).isEmpty());
        bad.baseUrl = QStringLiteral("http://127.0.0.1:9000/v1"); // local is fine
        QVERIFY(registry.validate(bad, true).isEmpty());
        bad.baseUrl = QStringLiteral("ftp://x");
        QVERIFY(!registry.validate(bad, true).isEmpty());
        bad.baseUrl = QStringLiteral("https://x");
        bad.id = QStringLiteral("../x");
        QVERIFY(!registry.validate(bad, true).isEmpty());
        bad.id = QStringLiteral("ok");
        bad.maxConcurrent = 0;
        QVERIFY(!registry.validate(bad, true).isEmpty());

        QVERIFY(registry.remove(QStringLiteral("openai")));
        QVERIFY(!registry.remove(QStringLiteral("openai")));
    }

    void providersRoundTripWithoutSecrets()
    {
        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath(QStringLiteral("providers.json"));
        ProviderRegistry registry;
        ProviderConfig p = *registry.provider(QStringLiteral("ollama"));
        p.defaultModel = QStringLiteral("llama3.1:8b");
        p.hasStoredKey = true;
        QVERIFY(registry.update(p));
        QVERIFY(registry.save(path));

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray text = file.readAll();
        QVERIFY(!text.contains("apiKey")); // never a key, only whether one exists
        QVERIFY(text.contains("hasStoredKey"));

        ProviderRegistry loaded;
        QVERIFY(loaded.load(path));
        QCOMPARE(loaded.providers(), registry.providers());

        ProviderRegistry missing;
        QVERIFY(missing.load(QDir(dir.path()).filePath(QStringLiteral("none.json"))));
        QCOMPARE(missing.providers(), ProviderRegistry::defaults());
    }

    // ---------------------------------------------------------------- Secrets

    void memorySecretStoreAnswersAsynchronously()
    {
        MemorySecretStore store;
        bool wrote = false;
        store.writeSecret(QStringLiteral("k"), QStringLiteral("s3cret"),
            [&](bool ok, const QString&) { wrote = ok; });
        QVERIFY(!wrote); // not yet: answers come on the event loop
        QTRY_VERIFY(wrote);

        QString value;
        bool found = false;
        store.readSecret(QStringLiteral("k"), [&](bool ok, const QString& v, const QString&) {
            found = ok;
            value = v;
        });
        QTRY_VERIFY(found);
        QCOMPARE(value, QStringLiteral("s3cret"));

        bool deleted = false;
        store.deleteSecret(QStringLiteral("k"), [&](bool ok, const QString&) { deleted = ok; });
        QTRY_VERIFY(deleted);
        QCOMPARE(store.count(), 0);

        bool missingDone = false, missingOk = true;
        store.readSecret(QStringLiteral("k"), [&](bool ok, const QString&, const QString&) {
            missingOk = ok;
            missingDone = true;
        });
        QTRY_VERIFY(missingDone);
        QVERIFY(!missingOk);
    }

    void systemStoreExists()
    {
        // Whether the OS store is usable depends on the machine (CI has no
        // unlocked keyring); this only checks one is created and named.
        auto store = SecretStore::createSystemStore();
        QVERIFY(store);
        QVERIFY(!store->backendName().isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestSafetyCore)
#include "tst_safetycore.moc"
