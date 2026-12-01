#include "core/providers/OpenAICompatibleProvider.h"
#include "support/FakeChatServer.h"

#include <QSignalSpy>
#include <QTcpServer>
#include <QTest>

#include <memory>

using namespace thunderhead::core;

namespace {

ProviderConfig configFor(const QString& baseUrl, int concurrent = 1)
{
    ProviderConfig c;
    c.id = QStringLiteral("fake");
    c.displayName = QStringLiteral("Fake");
    c.kind = ProviderKind::OpenAICompatible;
    c.billing = BillingKind::Local;
    c.baseUrl = baseUrl;
    c.defaultModel = QStringLiteral("default-model");
    c.maxConcurrent = concurrent;
    return c;
}

ChatRequest simpleRequest()
{
    ChatRequest r;
    r.messages << ChatMessage::system(QStringLiteral("sys"))
               << ChatMessage::user(QStringLiteral("hi"));
    return r;
}

// Watches a call from the moment it is made (calls delete themselves soon
// after they end, so watching must start before that).
struct Outcome {
    bool done = false;
    ChatResult result;
    QString error;
};

std::shared_ptr<Outcome> watch(ChatCall* call)
{
    auto outcome = std::make_shared<Outcome>();
    QObject::connect(call, &ChatCall::finished, [outcome](const ChatResult& r) {
        outcome->result = r;
        outcome->done = true;
    });
    QObject::connect(call, &ChatCall::failed, [outcome](const QString& e) {
        outcome->error = e;
        outcome->done = true;
    });
    return outcome;
}

// Waits for a watched call to end; returns its result (error in *error).
ChatResult waitFor(const std::shared_ptr<Outcome>& outcome, QString* error = nullptr)
{
    if (!QTest::qWaitFor([&] { return outcome->done; }, 10000))
        outcome->error = QStringLiteral("timed out waiting for the call");
    if (error)
        *error = outcome->error;
    return outcome->result;
}

} // namespace

class TestProviders : public QObject {
    Q_OBJECT
private slots:
    void requestBodyFormat()
    {
        ChatRequest r;
        r.messages << ChatMessage::system(QStringLiteral("be good"))
                   << ChatMessage::user(QStringLiteral("do it"));
        ChatMessage reply;
        reply.role = ChatMessage::Role::Assistant;
        reply.toolCalls << ToolCall { QStringLiteral("c1"), QStringLiteral("read_file"),
            QStringLiteral(R"({"path":"a"})") };
        r.messages << reply
                   << ChatMessage::toolResult(QStringLiteral("c1"), QStringLiteral("content"));
        r.tools << ToolSpec { QStringLiteral("read_file"), QStringLiteral("Read"),
            QJsonObject { { QStringLiteral("type"), QStringLiteral("object") } } };

        const QJsonObject body = OpenAICompatibleProvider::requestBody(r, QStringLiteral("qwen"));
        QCOMPARE(
            body.value(QStringLiteral("model")).toString(), QStringLiteral("qwen")); // fallback
        QVERIFY(body.value(QStringLiteral("stream")).toBool());
        const QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
        QCOMPARE(messages.size(), 4);
        QCOMPARE(messages.at(0).toObject().value(QStringLiteral("role")).toString(),
            QStringLiteral("system"));
        const QJsonObject call = messages.at(2)
                                     .toObject()
                                     .value(QStringLiteral("tool_calls"))
                                     .toArray()
                                     .first()
                                     .toObject();
        QCOMPARE(call.value(QStringLiteral("id")).toString(), QStringLiteral("c1"));
        QCOMPARE(call.value(QStringLiteral("function"))
                     .toObject()
                     .value(QStringLiteral("arguments"))
                     .toString(),
            QStringLiteral(R"({"path":"a"})"));
        QCOMPARE(messages.at(3).toObject().value(QStringLiteral("tool_call_id")).toString(),
            QStringLiteral("c1"));
        QCOMPARE(body.value(QStringLiteral("tools"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("function"))
                     .toObject()
                     .value(QStringLiteral("name"))
                     .toString(),
            QStringLiteral("read_file"));

        r.model = QStringLiteral("explicit");
        QCOMPARE(OpenAICompatibleProvider::requestBody(r, QStringLiteral("qwen"))
                     .value(QStringLiteral("model"))
                     .toString(),
            QStringLiteral("explicit"));
        r.model.clear();
        QCOMPARE(OpenAICompatibleProvider::requestBody(r, QString())
                     .value(QStringLiteral("model"))
                     .toString(),
            QStringLiteral("default"));
    }

    void streamsText()
    {
        FakeChatServer server;
        server.enqueue(FakeChatServer::text(QStringLiteral("Hello, world. Done."), 12, 7));
        OpenAICompatibleProvider provider(configFor(server.baseUrl()));
        ChatCall* call = provider.chat(simpleRequest());
        QStringList deltas;
        connect(call, &ChatCall::textDelta, this, [&](const QString& t) { deltas << t; });
        auto watched = watch(call);
        QString error;
        const ChatResult r = waitFor(watched, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(r.text, QStringLiteral("Hello, world. Done."));
        QVERIFY(deltas.size() > 1); // it streamed
        QCOMPARE(deltas.join(QString()), r.text);
        QCOMPARE(r.finishReason, QStringLiteral("stop"));
        QCOMPARE(r.model, QStringLiteral("fake-model"));
        QVERIFY(r.usage.reported);
        QCOMPARE(r.usage.inputTokens, qint64(12));
        QCOMPARE(r.usage.outputTokens, qint64(7));
        QVERIFY(r.toolCalls.isEmpty());
        QCOMPARE(server.requests.size(), 1);
        QCOMPARE(server.requests.first().value(QStringLiteral("model")).toString(),
            QStringLiteral("default-model"));
    }

    void assemblesToolCallFragments()
    {
        FakeChatServer server;
        server.enqueue(
            FakeChatServer::toolCall(QStringLiteral("call_7"), QStringLiteral("write_file"),
                { { QStringLiteral("path"), QStringLiteral("src/main.py") },
                    { QStringLiteral("content"), QStringLiteral("print('hi')\n") } }));
        OpenAICompatibleProvider provider(configFor(server.baseUrl()));
        const ChatResult r = waitFor(watch(provider.chat(simpleRequest())));
        QCOMPARE(r.toolCalls.size(), 1);
        QCOMPARE(r.toolCalls.first().id, QStringLiteral("call_7"));
        QCOMPARE(r.toolCalls.first().name, QStringLiteral("write_file"));
        const QJsonObject args
            = QJsonDocument::fromJson(r.toolCalls.first().argumentsJson.toUtf8()).object();
        QCOMPARE(args.value(QStringLiteral("content")).toString(), QStringLiteral("print('hi')\n"));
        QCOMPARE(r.finishReason, QStringLiteral("tool_calls"));
    }

    void missingToolCallIdsAreFilledIn()
    {
        FakeChatServer server;
        server.enqueue(FakeChatServer::toolCall(QString(), QStringLiteral("list_dir"),
            { { QStringLiteral("path"), QStringLiteral(".") } }));
        OpenAICompatibleProvider provider(configFor(server.baseUrl()));
        const ChatResult r = waitFor(watch(provider.chat(simpleRequest())));
        QCOMPARE(r.toolCalls.size(), 1);
        QVERIFY(!r.toolCalls.first().id.isEmpty());
    }

    void reportsServerErrors()
    {
        FakeChatServer server;
        server.enqueue(FakeChatServer::error(404, QStringLiteral("model 'nope' not found")));
        OpenAICompatibleProvider provider(configFor(server.baseUrl()));
        QString error;
        waitFor(watch(provider.chat(simpleRequest())), &error);
        QVERIFY2(error.contains(QStringLiteral("404")), qPrintable(error));
        QVERIFY2(error.contains(QStringLiteral("model 'nope' not found")), qPrintable(error));
    }

    void reportsUnreachableServer()
    {
        // Find a free port, then close it again: nothing listens there.
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
        const quint16 port = probe.serverPort();
        probe.close();
        OpenAICompatibleProvider provider(
            configFor(QStringLiteral("http://127.0.0.1:%1/v1").arg(port)));
        QString error;
        waitFor(watch(provider.chat(simpleRequest())), &error);
        QVERIFY2(error.startsWith(QStringLiteral("Cannot reach Fake")), qPrintable(error));
    }

    void queuesBeyondTheConcurrencyLimit()
    {
        FakeChatServer server;
        server.setHolding(true);
        server.enqueue(FakeChatServer::text(QStringLiteral("one")));
        server.enqueue(FakeChatServer::text(QStringLiteral("two")));
        OpenAICompatibleProvider provider(configFor(server.baseUrl(), 1)); // like PolyStrata

        ChatCall* first = provider.chat(simpleRequest());
        ChatCall* second = provider.chat(simpleRequest());
        auto firstDone = watch(first);
        auto secondDone = watch(second);
        QVERIFY(!first->isQueued());
        QVERIFY(second->isQueued());
        QCOMPARE(provider.runningCount(), 1);
        QCOMPARE(provider.queuedCount(), 1);

        QTRY_COMPARE(server.requests.size(), 1); // only one reached the server
        server.setHolding(false);
        const ChatResult a = waitFor(firstDone);
        QTRY_COMPARE(server.requests.size(), 2);
        server.release();
        const ChatResult b = waitFor(secondDone);
        QCOMPARE(a.text, QStringLiteral("one"));
        QCOMPARE(b.text, QStringLiteral("two"));
        QCOMPARE(server.maxOpen, 1);
        QCOMPARE(provider.runningCount(), 0);
    }

    void cancellingFreesTheSlot()
    {
        FakeChatServer server;
        server.setHolding(true);
        server.enqueue(FakeChatServer::text(QStringLiteral("late")));
        server.enqueue(FakeChatServer::text(QStringLiteral("next")));
        OpenAICompatibleProvider provider(configFor(server.baseUrl(), 1));

        ChatCall* running = provider.chat(simpleRequest());
        ChatCall* waiting = provider.chat(simpleRequest());
        ChatCall* third = provider.chat(simpleRequest());
        auto thirdDone = watch(third);
        QString waitingError;
        connect(waiting, &ChatCall::failed, this, [&](const QString& e) { waitingError = e; });
        waiting->cancel(); // never reaches the server
        QCOMPARE(waitingError, QStringLiteral("cancelled"));
        QCOMPARE(provider.queuedCount(), 1);

        QString runningError;
        connect(running, &ChatCall::failed, this, [&](const QString& e) { runningError = e; });
        QTRY_COMPARE(server.requests.size(), 1);
        running->cancel();
        QCOMPARE(runningError, QStringLiteral("cancelled"));
        server.setHolding(false);
        // The third call now gets the slot.
        QTRY_COMPARE(server.requests.size(), 2);
        server.release();
        QString error;
        waitFor(thirdDone, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }

    void listsModels()
    {
        FakeChatServer server;
        server.setModels({ QStringLiteral("qwen2.5-coder:14b"), QStringLiteral("llama3.1:8b") });
        OpenAICompatibleProvider provider(configFor(server.baseUrl()));
        QStringList models;
        QString error = QStringLiteral("unset");
        provider.listModels([&](const QStringList& m, const QString& e) {
            models = m;
            error = e;
        });
        QTRY_VERIFY(error != QStringLiteral("unset"));
        QVERIFY(error.isEmpty());
        QCOMPARE(models,
            QStringList({ QStringLiteral("qwen2.5-coder:14b"), QStringLiteral("llama3.1:8b") }));
    }

    void sendsApiKeyOnlyWhenSet()
    {
        OpenAICompatibleProvider provider(configFor(QStringLiteral("https://api.example.com/v1")));
        QVERIFY(
            provider.makeRequest(QStringLiteral("models")).rawHeader("Authorization").isEmpty());
        provider.setApiKey(QStringLiteral("sk-1"));
        QCOMPARE(provider.makeRequest(QStringLiteral("models")).rawHeader("Authorization"),
            QByteArray("Bearer sk-1"));
        QCOMPARE(provider.makeRequest(QStringLiteral("models")).url().toString(),
            QStringLiteral("https://api.example.com/v1/models"));
    }
};

QTEST_GUILESS_MAIN(TestProviders)
#include "tst_providers.moc"
