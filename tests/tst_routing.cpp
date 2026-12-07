// Model routing (M5.5): the model catalog, per-run results, paid agents on
// API keys with budgets, model-server checks before tasks start, task
// chains, custom roles, and the tools the Thunderhead chooses models with.

#include "core/mcp/McpServer.h"
#include "core/model/ExampleWorkspace.h"
#include "core/model/Workspace.h"
#include "core/persistence/WorkspaceStore.h"
#include "core/providers/ModelCatalog.h"
#include "core/providers/ProviderHealth.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/runtime/RuntimeManager.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/secrets/SecretStore.h"
#include "core/spending/SpendLedger.h"
#include "core/thunderhead/TaskScheduler.h"
#include "core/thunderhead/Thunderhead.h"
#include "core/thunderhead/ThunderheadSession.h"
#include "support/FakeChatServer.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>

using namespace thunderhead::core;

namespace {

const QString kScript = QStringLiteral("example-python-script");
const QString kResearch = QStringLiteral("example-research");
const QString kAda = QStringLiteral("example-ada");
const QString kGrace = QStringLiteral("example-grace");
const QString kLovelace = QStringLiteral("example-lovelace");

// A port nothing listens on.
QString deadUrl()
{
    QTcpServer probe;
    probe.listen(QHostAddress::LocalHost, 0);
    const quint16 port = probe.serverPort();
    probe.close();
    return QStringLiteral("http://127.0.0.1:%1/v1").arg(port);
}

struct Fixture {
    QTemporaryDir wsDir;
    QTemporaryDir project;
    std::unique_ptr<Workspace> ws = createExampleWorkspace(QStringLiteral("Routing"));
    ActivityMonitor monitor;
    ApprovalQueue approvals;
    SafetySwitch safety;
    SpendLedger ledger;
    ProviderRegistry providers;
    ModelCatalog catalog;
    MemorySecretStore secrets;
    FakeChatServer local; // "Ollama"
    FakeChatServer paid; // a paid service
    std::unique_ptr<ProviderHealth> health;
    std::unique_ptr<RuntimeManager> runtime;
    std::unique_ptr<Thunderhead> th;

    Fixture()
    {
        ledger.open(QStringLiteral(":memory:"));
        Room room = *ws->room(kScript);
        room.location = { LocationKind::Local, project.path() };
        ws->updateRoom(room);
        Room research = *ws->room(kResearch);
        research.location = { LocationKind::Local, project.path() };
        ws->updateRoom(research);

        ProviderConfig ollama = *providers.provider(QStringLiteral("ollama"));
        ollama.baseUrl = local.baseUrl();
        providers.update(ollama);
        ProviderConfig polystrata = *providers.provider(QStringLiteral("polystrata"));
        polystrata.enabled = false; // not part of these tests
        providers.update(polystrata);
        ProviderConfig cloud;
        cloud.id = QStringLiteral("cloud");
        cloud.displayName = QStringLiteral("Cloud");
        cloud.kind = ProviderKind::OpenAICompatible;
        cloud.billing = BillingKind::ApiKey;
        cloud.baseUrl = paid.baseUrl();
        cloud.defaultModel = QStringLiteral("cheap-1");
        cloud.maxConcurrent = 2;
        cloud.hasStoredKey = true;
        cloud.dailyBudgetUsd = 1.0;
        providers.add(cloud);
        secrets.writeSecret(
            cloud.secretKey(), QStringLiteral("sk-test-123"), [](bool, const QString&) {});
        local.setModels({ QStringLiteral("qwen2.5-coder:14b"), QStringLiteral("qwen2.5-coder:7b"),
            QStringLiteral("llama3.1:8b") });
        paid.setModels({ QStringLiteral("cheap-1"), QStringLiteral("smart-1") });

        health = std::make_unique<ProviderHealth>(&providers, &secrets, &catalog);
        runtime = std::make_unique<RuntimeManager>(
            *ws, wsDir.path(), &monitor, &approvals, &safety, &ledger, &providers);
        runtime->setSecretStore(&secrets);
        runtime->setModelCatalog(&catalog);
        ThunderheadContext context;
        context.workspace = ws.get();
        context.workspaceDir = wsDir.path();
        context.monitor = &monitor;
        context.approvals = &approvals;
        context.safety = &safety;
        context.ledger = &ledger;
        context.providers = &providers;
        context.runtime = runtime.get();
        context.health = health.get();
        context.catalog = &catalog;
        th = std::make_unique<Thunderhead>(context);
    }
    ~Fixture()
    {
        th.reset();
        runtime.reset();
    }

    void putOnCloud(const QString& agentId, const QString& model, double limit)
    {
        Agent a = *ws->agent(agentId);
        a.provider = { QStringLiteral("cloud"), model };
        a.permissions.spendLimitUsd = limit;
        ws->updateAgent(a);
    }
    void price(const QString& provider, const QString& model, double in, double out)
    {
        ModelInfo m;
        if (const ModelInfo* known = catalog.model(provider, model))
            m = *known;
        m.providerId = provider;
        m.model = model;
        m.inputPerMTokUsd = in;
        m.outputPerMTokUsd = out;
        catalog.set(m);
    }
    QString call(const QString& tool, const QJsonObject& args, bool* isError = nullptr)
    {
        McpClient client;
        client.agentId = Workspace::thunderheadRoomId();
        McpCall* c = th->mcpServer()->call(client, tool, args);
        if (!c)
            return QStringLiteral("(no such tool)");
        QSignalSpy finished(c, &McpCall::finished);
        if (!finished.wait(10000))
            return QStringLiteral("(no answer)");
        if (isError)
            *isError = finished.first().at(1).toBool();
        return finished.first().at(0).toString();
    }
    McpCall* start(const QString& tool, const QJsonObject& args)
    {
        McpClient client;
        client.agentId = Workspace::thunderheadRoomId();
        return th->mcpServer()->call(client, tool, args);
    }
    static QString idOf(const QString& result)
    {
        return QJsonDocument::fromJson(result.section(QLatin1Char('\n'), 0, 0).toUtf8())
            .object()
            .value(QStringLiteral("id"))
            .toString();
    }
    QString chatText() const
    {
        QStringList lines;
        for (const ChatEntry& e : th->chat()->entries())
            lines << e.text;
        return lines.join(QLatin1Char('\n'));
    }
};

FakeChatServer::Reply finish(const QString& summary, int in = 1000, int out = 500)
{
    return FakeChatServer::toolCall(QStringLiteral("c-done"), QStringLiteral("complete_task"),
        { { QStringLiteral("summary"), summary } }, in, out);
}

} // namespace

class TestRouting : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // ---------------------------------------------------------------- Catalog

    void catalogKeepsWhatIsKnown()
    {
        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath(QStringLiteral("models.json"));
        ModelCatalog catalog;
        catalog.setAutoSavePath(path);
        catalog.mergeListed(QStringLiteral("ollama"),
            { QStringLiteral("qwen2.5-coder:14b"), QStringLiteral("llama3.1:latest") });
        QCOMPARE(catalog.modelsOf(QStringLiteral("ollama")).size(), 2);
        // ":latest" is implied.
        QVERIFY(catalog.model(QStringLiteral("ollama"), QStringLiteral("llama3.1")));
        catalog.mergeDetails(QStringLiteral("ollama"), QStringLiteral("qwen2.5-coder:14b"),
            QStringLiteral("14.8B"), QStringLiteral("Q4_K_M"), 32768, ModelInfo::Tools::Yes);
        QString error;
        QVERIFY(!catalog.setAssessment(QStringLiteral("ollama"), QStringLiteral("llama3.1"),
            QStringLiteral("huge"), QStringLiteral("x"), &error));
        QVERIFY(catalog.setAssessment(QStringLiteral("ollama"), QStringLiteral("llama3.1"),
            QStringLiteral("small"), QStringLiteral("Fine for summaries; weak at code."), &error));

        // A model the server no longer lists is kept, marked unavailable.
        catalog.mergeListed(QStringLiteral("ollama"), { QStringLiteral("qwen2.5-coder:14b") });
        QVERIFY(!catalog.model(QStringLiteral("ollama"), QStringLiteral("llama3.1"))->installed);

        ModelCatalog reloaded;
        QVERIFY(reloaded.load(path));
        QCOMPARE(reloaded.models(), catalog.models());
        const ModelInfo* qwen
            = reloaded.model(QStringLiteral("ollama"), QStringLiteral("qwen2.5-coder:14b"));
        QCOMPARE(qwen->parameterSize, QStringLiteral("14.8B"));
        QCOMPARE(qwen->contextTokens, 32768);
        QCOMPARE(qwen->tools, ModelInfo::Tools::Yes);
        QCOMPARE(reloaded.model(QStringLiteral("ollama"), QStringLiteral("llama3.1"))->tier,
            QStringLiteral("small"));

        // Prices: local and subscription cost nothing; paid needs a price.
        ProviderConfig paid;
        paid.id = QStringLiteral("cloud");
        paid.billing = BillingKind::ApiKey;
        bool known = true;
        QCOMPARE(catalog.costUsd(paid, QStringLiteral("x"), 1'000'000, 0, &known), 0.0);
        QVERIFY(!known);
        ModelInfo priced;
        priced.providerId = QStringLiteral("cloud");
        priced.model = QStringLiteral("x");
        priced.inputPerMTokUsd = 0.5;
        priced.outputPerMTokUsd = 2.0;
        catalog.set(priced);
        QCOMPARE(catalog.costUsd(paid, QStringLiteral("x"), 2'000'000, 500'000, &known), 2.0);
        QVERIFY(known);
        ProviderConfig ollama = ProviderRegistry::defaults().at(1);
        QCOMPARE(
            catalog.costUsd(ollama, QStringLiteral("qwen2.5-coder:14b"), 10'000'000, 0, &known),
            0.0);
        QVERIFY(known);
        QCOMPARE(ModelCatalog::effectiveModel(ollama, QString()), ollama.defaultModel);

        // Presets for the user's services: paid, OpenAI-compatible, keyed.
        QStringList ids;
        for (const ProviderConfig& p : ProviderRegistry::presets()) {
            ids << p.id;
            if (p.billing == BillingKind::ApiKey) {
                QCOMPARE(p.kind, ProviderKind::OpenAICompatible);
                QVERIFY(p.baseUrl.startsWith(QStringLiteral("https://")));
            }
        }
        for (const char* id : { "gemini", "mistral", "nvidia-nim", "hyperbolic", "aimlapi", "zai" })
            QVERIFY2(ids.contains(QString::fromLatin1(id)), id);
    }

    void ledgerKeepsTrackRecords()
    {
        SpendLedger ledger;
        QVERIFY(ledger.open(QStringLiteral(":memory:")));
        auto run
            = [&ledger](const char* agent, const char* model, const char* outcome, double cost) {
                  RunRecord r;
                  r.agentId = QString::fromLatin1(agent);
                  r.providerId = QStringLiteral("cloud");
                  r.model = QString::fromLatin1(model);
                  r.outcome = QString::fromLatin1(outcome);
                  r.turns = 4;
                  r.costUsd = cost;
                  r.seconds = 30;
                  QVERIFY(ledger.recordRun(r));
              };
        run("ada", "cheap-1", "completed", 0.01);
        run("ada", "cheap-1", "blocked", 0.02);
        run("grace", "smart-1", "completed", 0.5);
        const QList<RunStats> byModel = ledger.runStatsByModel();
        QCOMPARE(byModel.size(), 2);
        QCOMPARE(byModel.first().key, QStringLiteral("cheap-1"));
        QCOMPARE(byModel.first().runs, 2);
        QCOMPARE(byModel.first().completed, 1);
        QCOMPARE(byModel.first().blocked, 1);
        QCOMPARE(byModel.first().turns, 8);
        QVERIFY(qAbs(byModel.first().costUsd - 0.03) < 1e-9);
        QCOMPARE(ledger.runStatsByAgent().size(), 2);
        QCOMPARE(ledger.recentRuns(1).first().agentId, QStringLiteral("grace"));

        UsageRecord u;
        u.providerId = QStringLiteral("cloud");
        u.agentId = QStringLiteral("ada");
        u.billing = BillingKind::ApiKey;
        u.costUsd = 0.25;
        QVERIFY(ledger.record(u));
        QCOMPARE(ledger.spentTodayByProviderUsd(QStringLiteral("cloud")), 0.25);
        QCOMPARE(ledger.spentTodayByProviderUsd(QStringLiteral("other")), 0.0);
    }

    // ---------------------------------------------------------------- Spending

    void budgetsDecidePaidCalls()
    {
        Fixture f;
        f.putOnCloud(kAda, QStringLiteral("cheap-1"), 0.5);
        const PermissionEnforcer enforcer(*f.ws, &f.safety, &f.ledger, &f.providers);
        ActionRequest spend;
        spend.agentId = kAda;
        spend.kind = ActionKind::Spend;
        spend.providerId = QStringLiteral("cloud");
        spend.costUsd = 0.1;
        QCOMPARE(enforcer.check(spend).verdict, Verdict::Allow);

        // Past the provider's budget ($1/day): ask.
        UsageRecord u;
        u.providerId = QStringLiteral("cloud");
        u.agentId = kGrace;
        u.billing = BillingKind::ApiKey;
        u.costUsd = 0.95;
        f.ledger.record(u);
        Decision d = enforcer.check(spend);
        QCOMPARE(d.verdict, Verdict::NeedsApproval);
        QVERIFY2(d.reason.contains(QStringLiteral("daily budget")), qPrintable(d.reason));

        // Past the agent's own limit: ask too.
        ProviderConfig cloud = *f.providers.provider(QStringLiteral("cloud"));
        cloud.dailyBudgetUsd = 100.0;
        QVERIFY(f.providers.update(cloud));
        QCOMPARE(enforcer.check(spend).verdict, Verdict::Allow);
        spend.costUsd = 0.6;
        QCOMPARE(enforcer.check(spend).verdict, Verdict::NeedsApproval);
    }

    void paidAgentsRunWithinBudget()
    {
        Fixture f;
        f.putOnCloud(kAda, QStringLiteral("cheap-1"), 1.0);
        f.price(QStringLiteral("cloud"), QStringLiteral("cheap-1"), 1.0, 4.0);
        f.paid.enqueue(FakeChatServer::toolCall(QStringLiteral("c1"), QStringLiteral("write_file"),
            { { QStringLiteral("path"), QStringLiteral("a.py") },
                { QStringLiteral("content"), QStringLiteral("x = 1\n") } },
            1000, 200));
        f.paid.enqueue(finish(QStringLiteral("Wrote a.py"), 2000, 100));

        QSignalSpy ended(f.runtime.get(), &RuntimeManager::runEnded);
        QString error;
        QVERIFY2(
            f.runtime->startTask(QStringLiteral("example-task-write"), &error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 15000);
        QCOMPARE(ended.first().at(2).value<RunOutcome>(), RunOutcome::Completed);
        QCOMPARE(f.approvals.history().size(), 0); // within budget: nobody asked

        // The key went in the header, read from the keychain.
        QCOMPARE(f.paid.authorizations.first(), QByteArray("Bearer sk-test-123"));
        // Priced from the catalog: (1000+2000) in at $1/M, (200+100) out at $4/M.
        const double expected = 3000 * 1.0 / 1e6 + 300 * 4.0 / 1e6;
        QVERIFY(qAbs(f.ledger.spentTodayByProviderUsd(QStringLiteral("cloud")) - expected) < 1e-9);
        // And the run is on the model's record.
        const QList<RunStats> stats = f.ledger.runStatsByModel();
        QCOMPARE(stats.size(), 1);
        QCOMPARE(stats.first().providerId, QStringLiteral("cloud"));
        QCOMPARE(stats.first().key, QStringLiteral("cheap-1"));
        QCOMPARE(stats.first().completed, 1);
        QVERIFY(qAbs(stats.first().costUsd - expected) < 1e-9);
        QCOMPARE(f.ledger.recentRuns(1).first().turns, 2);
    }

    void paidCallsAskBeyondBudgetsAndWithoutPrices()
    {
        Fixture f;
        // No price for this model: asked once for the run.
        f.putOnCloud(kAda, QStringLiteral("smart-1"), 1.0);
        f.paid.enqueue(finish(QStringLiteral("Done")));
        QSignalSpy ended(f.runtime.get(), &RuntimeManager::runEnded);
        QString error;
        QVERIFY(f.runtime->startTask(QStringLiteral("example-task-write"), &error));
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        QVERIFY(f.approvals.pending().first().action.describe().contains(
            QStringLiteral("price is not set")));
        QCOMPARE(f.monitor.activity(kAda).state, AgentState::WaitingApproval);
        QVERIFY(f.paid.requests.isEmpty()); // nothing sent before you said yes
        QVERIFY(f.approvals.approve(f.approvals.pending().first().id));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 15000);
        QCOMPARE(ended.first().at(2).value<RunOutcome>(), RunOutcome::Completed);

        // Priced, but the agent may not spend: asked per call; no = blocked.
        f.putOnCloud(kAda, QStringLiteral("cheap-1"), 0.0);
        f.price(QStringLiteral("cloud"), QStringLiteral("cheap-1"), 1.0, 1.0);
        Task task = *f.ws->task(QStringLiteral("example-task-write"));
        task.status = TaskStatus::Todo;
        QVERIFY(f.ws->updateTask(task));
        QVERIFY(f.runtime->startTask(QStringLiteral("example-task-write"), &error));
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        QCOMPARE(f.approvals.pending().first().action.kind, ActionKind::Spend);
        QVERIFY(f.approvals.deny(f.approvals.pending().first().id));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 2, 15000);
        QCOMPARE(ended.at(1).at(2).value<RunOutcome>(), RunOutcome::Blocked);

        // No key saved: refused before starting.
        ProviderConfig cloud = *f.providers.provider(QStringLiteral("cloud"));
        cloud.hasStoredKey = false;
        QVERIFY(f.providers.update(cloud));
        task = *f.ws->task(QStringLiteral("example-task-write"));
        task.status = TaskStatus::Todo;
        QVERIFY(f.ws->updateTask(task));
        QVERIFY(!f.runtime->startTask(QStringLiteral("example-task-write"), &error));
        QVERIFY(error.contains(QStringLiteral("No API key")));
    }

    // ---------------------------------------------------------------- Health

    void serversAreCheckedBeforeUse()
    {
        Fixture f;
        f.local.showReplies.insert(QStringLiteral("qwen2.5-coder:14b"),
            QJsonObject {
                { QStringLiteral("details"),
                    QJsonObject { { QStringLiteral("parameter_size"), QStringLiteral("14.8B") },
                        { QStringLiteral("quantization_level"), QStringLiteral("Q4_K_M") } } },
                { QStringLiteral("model_info"),
                    QJsonObject { { QStringLiteral("qwen2.context_length"), 32768 } } },
                { QStringLiteral("capabilities"),
                    QJsonArray { QStringLiteral("completion"), QStringLiteral("tools") } } });

        // Reachable: models go into the catalog, with Ollama's details.
        ProviderStatus status;
        f.health->check(
            QStringLiteral("ollama"), false, [&status](const ProviderStatus& s) { status = s; });
        QTRY_VERIFY(status.state != ProviderStatus::State::Unknown);
        QCOMPARE(status.state, ProviderStatus::State::Reachable);
        QVERIFY(status.hasModel(QStringLiteral("llama3.1:8b")));
        QTRY_COMPARE(f.catalog.model(QStringLiteral("ollama"), QStringLiteral("qwen2.5-coder:14b"))
                         ->parameterSize,
            QStringLiteral("14.8B"));
        const ModelInfo* qwen
            = f.catalog.model(QStringLiteral("ollama"), QStringLiteral("qwen2.5-coder:14b"));
        QCOMPARE(qwen->tools, ModelInfo::Tools::Yes);
        QCOMPARE(qwen->contextTokens, 32768);
        QVERIFY(
            !ProviderHealth::problemFor(status, QStringLiteral("Ollama"), QStringLiteral("phi4"))
                 .isEmpty());

        // Within a minute the answer comes from memory.
        const int listings = f.local.modelListings;
        bool answered = false;
        f.health->check(QStringLiteral("ollama"), false,
            [&answered](const ProviderStatus&) { answered = true; });
        QVERIFY(answered);
        QCOMPARE(f.local.modelListings, listings);

        // The paid service got the key; a refused key and a loading server read as such.
        status = {};
        f.health->check(
            QStringLiteral("cloud"), true, [&status](const ProviderStatus& s) { status = s; });
        QTRY_COMPARE(status.state, ProviderStatus::State::Reachable);
        QCOMPARE(f.paid.authorizations.last(), QByteArray("Bearer sk-test-123"));
        f.paid.modelsStatus = 401;
        status = {};
        f.health->check(
            QStringLiteral("cloud"), true, [&status](const ProviderStatus& s) { status = s; });
        QTRY_COMPARE(status.state, ProviderStatus::State::KeyRefused);
        f.local.modelsStatus = 503;
        status = {};
        f.health->check(
            QStringLiteral("ollama"), true, [&status](const ProviderStatus& s) { status = s; });
        QTRY_COMPARE(status.state, ProviderStatus::State::Loading);

        // Nothing listening.
        ProviderConfig ollama = *f.providers.provider(QStringLiteral("ollama"));
        ollama.baseUrl = deadUrl();
        QVERIFY(f.providers.update(ollama));
        status = {};
        f.health->check(
            QStringLiteral("ollama"), true, [&status](const ProviderStatus& s) { status = s; });
        QTRY_COMPARE(status.state, ProviderStatus::State::Unreachable);
        QVERIFY(status.detail.contains(QStringLiteral("Is Ollama running")));
    }

    void tasksDoNotStartOnServersThatAreDown()
    {
        Fixture f;
        bool isError = false;
        const QString taskId = Fixture::idOf(f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("title"), QStringLiteral("Small job") } }));

        // The agent's model is not installed: no run starts.
        Agent ada = *f.ws->agent(kAda);
        ada.provider.model = QStringLiteral("phi4:14b");
        QVERIFY(f.ws->updateAgent(ada));
        QString result = f.call(QStringLiteral("assign_task"),
            { { QStringLiteral("task"), taskId }, { QStringLiteral("agent"), kAda } }, &isError);
        QVERIFY(isError);
        QVERIFY2(result.contains(QStringLiteral("does not have the model \"phi4:14b\"")),
            qPrintable(result));
        QVERIFY(!f.runtime->isRunning(kAda));
        QCOMPARE(f.ws->task(taskId)->status, TaskStatus::Todo);

        // The server is down: same, with why.
        ada.provider.model = QStringLiteral("qwen2.5-coder:14b");
        QVERIFY(f.ws->updateAgent(ada));
        ProviderConfig ollama = *f.providers.provider(QStringLiteral("ollama"));
        ollama.baseUrl = deadUrl();
        QVERIFY(f.providers.update(ollama));
        f.health->forget();
        result = f.call(QStringLiteral("assign_task"),
            { { QStringLiteral("task"), taskId }, { QStringLiteral("agent"), kAda } }, &isError);
        QVERIFY(isError);
        QVERIFY2(result.contains(QStringLiteral("Nothing answers")), qPrintable(result));
        QVERIFY(!f.runtime->isRunning(kAda));

        // check_providers reports it, per provider.
        result = f.call(QStringLiteral("check_providers"),
            { { QStringLiteral("provider"), QStringLiteral("ollama") } });
        QVERIFY2(result.contains(QStringLiteral("unreachable")), qPrintable(result));
    }

    // ---------------------------------------------------------------- Chains

    void chainsRunWithoutTheThunderhead()
    {
        Fixture f;
        f.local.enqueue(finish(QStringLiteral("Wrote main.py")));
        f.local.enqueue(finish(QStringLiteral("Tests pass")));
        // The reviewer is on a server that is down.
        ProviderConfig polystrata = *f.providers.provider(QStringLiteral("polystrata"));
        polystrata.enabled = true;
        polystrata.baseUrl = deadUrl();
        QVERIFY(f.providers.update(polystrata));
        Agent lovelace = *f.ws->agent(kLovelace);
        lovelace.provider = { QStringLiteral("polystrata"), QString() };
        QVERIFY(f.ws->updateAgent(lovelace));

        // write → test → review, set up in one go.
        bool isError = false;
        QString result = f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("title"), QStringLiteral("Write main.py") },
                { QStringLiteral("assignee"), kAda }, { QStringLiteral("start"), true } },
            &isError);
        QVERIFY2(!isError, qPrintable(result));
        const QString write = Fixture::idOf(result);
        result = f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("title"), QStringLiteral("Test main.py") },
                { QStringLiteral("assignee"), kGrace },
                { QStringLiteral("after"), QJsonArray { write } },
                { QStringLiteral("start"), true } },
            &isError);
        QVERIFY2(!isError, qPrintable(result));
        QVERIFY2(result.contains(QStringLiteral("starts it by itself")), qPrintable(result));
        const QString test = Fixture::idOf(result);
        QVERIFY(f.ws->task(test)->startWhenReady);
        QCOMPARE(f.ws->task(test)->dependsOn, QStringList { write });
        const QString review = Fixture::idOf(f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("title"), QStringLiteral("Review") },
                { QStringLiteral("assignee"), kLovelace },
                { QStringLiteral("after"), QJsonArray { test } },
                { QStringLiteral("start"), true } }));
        QVERIFY(f.ws->task(review)->startWhenReady);

        // Write finishes, Test starts by itself and finishes.
        QTRY_COMPARE_WITH_TIMEOUT(f.ws->task(test)->status, TaskStatus::Done, 20000);
        QCOMPARE(f.ws->task(write)->status, TaskStatus::Done);
        QVERIFY(!f.ws->task(test)->startWhenReady);
        const QString chat = f.chatText();
        QVERIFY2(
            chat.contains(QStringLiteral("(The chain continues by itself.)")), qPrintable(chat));
        QVERIFY(chat.contains(QStringLiteral("Grace started the chained task \"Test main.py\"")));

        // Review's server is down: blocked, and the Thunderhead is told.
        QTRY_COMPARE_WITH_TIMEOUT(f.ws->task(review)->status, TaskStatus::Blocked, 15000);
        QVERIFY(f.ws->task(review)->resultSummary.contains(QStringLiteral("did not start")));
        QVERIFY(f.chatText().contains(QStringLiteral("could not start and is blocked")));
        QVERIFY(!f.runtime->isRunning(kLovelace));
    }

    void busyAgentsGetTheirNextTaskWhenFree()
    {
        Fixture f;
        f.local.setHolding(true); // Ada's first task stays busy until released
        f.local.enqueue(finish(QStringLiteral("First done")));
        f.local.enqueue(finish(QStringLiteral("Second done")));
        bool isError = false;
        const QString first = Fixture::idOf(f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("title"), QStringLiteral("First") },
                { QStringLiteral("assignee"), kAda }, { QStringLiteral("start"), true } },
            &isError));
        QVERIFY(!isError);
        QTRY_VERIFY(f.runtime->isRunning(kAda));
        const QString result = f.call(QStringLiteral("create_task"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("title"), QStringLiteral("Second") },
                { QStringLiteral("assignee"), kAda }, { QStringLiteral("start"), true } },
            &isError);
        QVERIFY2(!isError, qPrintable(result));
        QVERIFY2(result.contains(QStringLiteral("its current task")), qPrintable(result));
        const QString second = Fixture::idOf(result);
        QVERIFY(f.ws->task(second)->startWhenReady);

        f.local.setHolding(false);
        QTRY_COMPARE_WITH_TIMEOUT(f.ws->task(second)->status, TaskStatus::Done, 20000);
        QCOMPARE(f.ws->task(first)->status, TaskStatus::Done);
    }

    void dependenciesAreValidatedAndSaved()
    {
        auto ws = createExampleWorkspace(QStringLiteral("Deps"));
        Task a = *ws->task(QStringLiteral("example-task-write"));
        Task b = *ws->task(QStringLiteral("example-task-test"));
        b.dependsOn = { a.id };
        b.startWhenReady = true;
        QString error;
        QVERIFY2(ws->updateTask(b, &error), qPrintable(error));
        // No cycles, no unknown tasks, not itself.
        a.dependsOn = { b.id };
        QVERIFY(!ws->updateTask(a, &error));
        QVERIFY(error.contains(QStringLiteral("wait for itself")));
        a.dependsOn = { QStringLiteral("nope") };
        QVERIFY(!ws->updateTask(a, &error));
        a.dependsOn = { a.id };
        QVERIFY(!ws->updateTask(a, &error));

        // Saved and loaded with the board.
        QTemporaryDir dir;
        QVERIFY(WorkspaceStore::save(*ws, dir.path(), &error));
        WorkspaceStore::LoadResult loaded = WorkspaceStore::load(dir.path());
        QVERIFY2(loaded.ok(), qPrintable(loaded.error));
        const Task* reloaded = loaded.workspace->task(b.id);
        QCOMPARE(reloaded->dependsOn, QStringList { a.id });
        QVERIFY(reloaded->startWhenReady);

        // Removing a task frees what waited for it.
        QVERIFY(ws->removeTask(a.id));
        QVERIFY(ws->task(b.id)->dependsOn.isEmpty());
    }

    // ---------------------------------------------------------------- Tools

    void thunderheadToolsForChoosingModels()
    {
        Fixture f;
        f.price(QStringLiteral("cloud"), QStringLiteral("cheap-1"), 0.1, 0.4);
        RunRecord r;
        r.agentId = kAda;
        r.providerId = QStringLiteral("ollama");
        r.model = QStringLiteral("qwen2.5-coder:7b");
        r.outcome = QStringLiteral("completed");
        r.turns = 6;
        QVERIFY(f.ledger.recordRun(r));

        // list_models, refreshed: servers asked, statuses and records shown.
        bool isError = false;
        QString result = f.call(
            QStringLiteral("list_models"), { { QStringLiteral("refresh"), true } }, &isError);
        QVERIFY2(!isError, qPrintable(result));
        const QJsonArray providers = QJsonDocument::fromJson(result.toUtf8())
                                         .object()
                                         .value(QStringLiteral("providers"))
                                         .toArray();
        QJsonObject ollama, cloud;
        for (const QJsonValue& v : providers) {
            if (v.toObject().value(QStringLiteral("id")) == QStringLiteral("ollama"))
                ollama = v.toObject();
            if (v.toObject().value(QStringLiteral("id")) == QStringLiteral("cloud"))
                cloud = v.toObject();
        }
        QCOMPARE(ollama.value(QStringLiteral("status")).toString(), QStringLiteral("reachable"));
        QCOMPARE(cloud.value(QStringLiteral("daily_budget_usd")).toDouble(), 1.0);
        QVERIFY(result.contains(QStringLiteral("\"track_record\"")));
        QVERIFY(result.contains(QStringLiteral("\"usd_per_mtok_in\":0.1")));
        // Models of no interest yet (unused, unrated, unpriced) are only counted.
        QCOMPARE(cloud.value(QStringLiteral("other_models_count")).toInt(), 1); // smart-1

        // rate_model: the Thunderhead's own notes, never prices.
        f.call(QStringLiteral("rate_model"),
            { { QStringLiteral("provider"), QStringLiteral("ollama") },
                { QStringLiteral("model"), QStringLiteral("qwen2.5-coder:7b") },
                { QStringLiteral("tier"), QStringLiteral("small") },
                { QStringLiteral("assessment"), QStringLiteral("Good at single-file edits.") } },
            &isError);
        QVERIFY(!isError);
        QCOMPARE(f.catalog.model(QStringLiteral("ollama"), QStringLiteral("qwen2.5-coder:7b"))
                     ->assessment,
            QStringLiteral("Good at single-file edits."));

        // A paid agent with a spending limit: one approval.
        McpCall* call = f.start(QStringLiteral("create_agent"),
            { { QStringLiteral("room"), kScript },
                { QStringLiteral("name"), QStringLiteral("Cheapo") },
                { QStringLiteral("role"), QStringLiteral("coder") },
                { QStringLiteral("provider"), QStringLiteral("cloud") },
                { QStringLiteral("daily_spend_limit_usd"), 0.5 } });
        QSignalSpy created(call, &McpCall::finished);
        QTRY_COMPARE(f.approvals.pendingCount(), 1);
        QVERIFY(f.approvals.pending().first().reason.contains(QStringLiteral("spend limit")));
        QVERIFY(f.approvals.approve(f.approvals.pending().first().id));
        QVERIFY2(!created.first().at(1).toBool(), qPrintable(created.first().at(0).toString()));
        const Agent* cheapo = f.ws->agent(Fixture::idOf(created.first().at(0).toString()));
        QCOMPARE(cheapo->permissions.spendLimitUsd, 0.5);
        QCOMPARE(cheapo->provider.providerId, QStringLiteral("cloud"));

        // A model that cannot call tools is refused for agents.
        ModelInfo noTools = *f.catalog.model(QStringLiteral("cloud"), QStringLiteral("smart-1"));
        noTools.tools = ModelInfo::Tools::No;
        f.catalog.set(noTools);
        result = f.call(QStringLiteral("create_agent"),
            { { QStringLiteral("room"), kScript }, { QStringLiteral("name"), QStringLiteral("X") },
                { QStringLiteral("role"), QStringLiteral("coder") },
                { QStringLiteral("provider"), QStringLiteral("cloud") },
                { QStringLiteral("model"), QStringLiteral("smart-1") } },
            &isError);
        QVERIFY(isError);
        QVERIFY(result.contains(QStringLiteral("cannot call tools")));

        // Custom roles.
        result = f.call(QStringLiteral("create_role"),
            { { QStringLiteral("name"), QStringLiteral("Doc writer") },
                { QStringLiteral("prompt"), QStringLiteral("Write clear README files.") },
                { QStringLiteral("tools"),
                    QJsonArray { QStringLiteral("read_file"), QStringLiteral("write_file") } } },
            &isError);
        QVERIFY2(!isError, qPrintable(result));
        QCOMPARE(Fixture::idOf(result), QStringLiteral("doc-writer"));
        QCOMPARE(f.ws->role(QStringLiteral("doc-writer"))->defaultTools,
            QStringList({ QStringLiteral("read_file"), QStringLiteral("write_file") }));
        f.call(QStringLiteral("update_role"),
            { { QStringLiteral("role"), QStringLiteral("Doc writer") },
                { QStringLiteral("tools"), QJsonArray { QStringLiteral("rm_rf") } } },
            &isError);
        QVERIFY(isError);
        f.call(QStringLiteral("update_role"),
            { { QStringLiteral("role"), QStringLiteral("doc-writer") },
                { QStringLiteral("prompt"), QStringLiteral("Write short READMEs.") } },
            &isError);
        QVERIFY(!isError);
        QCOMPARE(f.ws->role(QStringLiteral("doc-writer"))->systemPrompt,
            QStringLiteral("Write short READMEs."));

        // The charter puts the work on small models.
        const QString charter = Thunderhead::charter(QStringLiteral("W"));
        QVERIFY(charter.contains(QStringLiteral("smallest model that can plausibly do it")));
        QVERIFY(charter.contains(QStringLiteral("list_models")));
    }
};

QTEST_MAIN(TestRouting)
#include "tst_routing.moc"
