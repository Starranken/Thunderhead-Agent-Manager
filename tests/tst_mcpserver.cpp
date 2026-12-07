// The local MCP server: HTTP handling, authentication, the JSON-RPC methods,
// and tool calls that finish later or are cancelled.

#include "core/mcp/McpServer.h"
#include "core/model/Workspace.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QSignalSpy>
#include <QTcpSocket>
#include <QTest>

using namespace thunderhead::core;

namespace {

QJsonObject rpc(const QString& method, const QJsonObject& params = {}, int id = 1)
{
    return { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") }, { QStringLiteral("id"), id },
        { QStringLiteral("method"), method }, { QStringLiteral("params"), params } };
}

struct Response {
    int status = 0;
    QByteArray body;
    QJsonDocument json() const { return QJsonDocument::fromJson(body); }
};

// Raw HTTP over one socket: for headers and framing a QNetworkAccessManager
// would not let us choose.
QByteArray rawExchange(quint16 port, const QByteArray& request, int expectedResponses = 1)
{
    // The server runs on this thread: wait with the event loop, never block.
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.connectToHost(QHostAddress::LocalHost, port);
    QByteArray all;
    bool sent = false;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 5000) {
        QTest::qWait(10);
        if (!sent && socket.state() == QAbstractSocket::ConnectedState) {
            socket.write(request);
            sent = true;
        }
        all += socket.readAll();
        if (all.count("HTTP/1.1 ") >= expectedResponses) {
            // The last response is complete when its body is all there.
            const qsizetype head = all.lastIndexOf("HTTP/1.1 ");
            const qsizetype bodyStart = all.indexOf("\r\n\r\n", head);
            const qsizetype lengthAt = all.indexOf("Content-Length: ", head);
            if (bodyStart > 0 && lengthAt > 0) {
                const qsizetype lineEnd = all.indexOf("\r\n", lengthAt);
                const int length = all.mid(lengthAt + 16, lineEnd - lengthAt - 16).toInt();
                if (all.size() >= bodyStart + 4 + length)
                    break;
            }
        }
        if (sent && socket.state() == QAbstractSocket::UnconnectedState)
            break;
    }
    return all;
}

} // namespace

class TestMcpServer : public QObject {
    Q_OBJECT
private:
    McpServer* m_server = nullptr;
    QNetworkAccessManager* m_net = nullptr;
    QString m_thunderhead;
    QString m_worker;

    QNetworkReply* post(
        const QJsonDocument& body, const QString& token, const QByteArray& path = McpServer::kPath)
    {
        QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1%2")
                                         .arg(m_server->port())
                                         .arg(QString::fromLatin1(path))));
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setRawHeader("Accept", "application/json, text/event-stream");
        if (!token.isEmpty())
            request.setRawHeader("Authorization", "Bearer " + token.toLatin1());
        return m_net->post(request, body.toJson(QJsonDocument::Compact));
    }

    Response send(
        const QJsonDocument& body, const QString& token, const QByteArray& path = McpServer::kPath)
    {
        QNetworkReply* reply = post(body, token, path);
        QSignalSpy finished(reply, &QNetworkReply::finished);
        finished.wait(5000);
        Response r { reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
            reply->readAll() };
        reply->deleteLater();
        return r;
    }

    QJsonObject result(const QJsonObject& request, const QString& token)
    {
        return send(QJsonDocument(request), token).json().object();
    }

private slots:
    void init()
    {
        m_server = new McpServer;
        QVERIFY(m_server->start());
        m_net = new QNetworkAccessManager;
        m_net->setProxy(QNetworkProxy::NoProxy);
        m_thunderhead = m_server->issueToken(Workspace::thunderheadRoomId());
        m_worker = m_server->issueToken(QStringLiteral("agent-1"));

        McpTool echo;
        echo.name = QStringLiteral("echo");
        echo.description = QStringLiteral("Echo");
        echo.inputSchema = { { QStringLiteral("type"), QStringLiteral("object") } };
        echo.audience = McpAudience::Both;
        echo.handler = [](McpCall* call) {
            call->finish(call->client().agentId + QLatin1Char(':')
                + call->arguments().value(QStringLiteral("text")).toString());
        };
        m_server->addTool(echo);

        McpTool manage = echo;
        manage.name = QStringLiteral("manage");
        manage.audience = McpAudience::Thunderhead;
        manage.handler = [](McpCall* call) { call->fail(QStringLiteral("nope")); };
        m_server->addTool(manage);

        // Finishes only when the test says so.
        McpTool slow = echo;
        slow.name = QStringLiteral("slow");
        slow.audience = McpAudience::Both;
        slow.handler = [this](McpCall* call) { m_slow = call; };
        m_server->addTool(slow);
    }

    void cleanup()
    {
        delete m_net;
        delete m_server;
        m_slow = nullptr;
    }

    void initializeAndListTools()
    {
        const QJsonObject init
            = result(rpc(QStringLiteral("initialize"),
                         { { QStringLiteral("protocolVersion"), QStringLiteral("2025-03-26") } }),
                m_worker);
        const QJsonObject r = init.value(QStringLiteral("result")).toObject();
        QCOMPARE(
            r.value(QStringLiteral("protocolVersion")).toString(), QStringLiteral("2025-03-26"));
        QVERIFY(
            r.value(QStringLiteral("capabilities")).toObject().contains(QStringLiteral("tools")));
        QCOMPARE(r.value(QStringLiteral("serverInfo")).toObject().value(QStringLiteral("name")),
            QStringLiteral("thunderhead"));

        auto names = [this](const QString& token) {
            QStringList list;
            for (const QJsonValue& t : result(rpc(QStringLiteral("tools/list")), token)
                                           .value(QStringLiteral("result"))
                                           .toObject()
                                           .value(QStringLiteral("tools"))
                                           .toArray())
                list << t.toObject().value(QStringLiteral("name")).toString();
            return list;
        };
        QCOMPARE(names(m_thunderhead),
            QStringList(
                { QStringLiteral("echo"), QStringLiteral("manage"), QStringLiteral("slow") }));
        QCOMPARE(names(m_worker), QStringList({ QStringLiteral("echo"), QStringLiteral("slow") }));

        QCOMPARE(McpServer::negotiateVersion(QStringLiteral("2099-01-01")),
            QStringLiteral("2099-01-01"));
        QCOMPARE(McpServer::negotiateVersion(QStringLiteral("2020-01-01")),
            QStringLiteral("2025-06-18"));
        QCOMPARE(
            McpServer::negotiateVersion(QStringLiteral("garbage")), QStringLiteral("2025-06-18"));
    }

    void toolCallsKnowTheirCaller()
    {
        QJsonObject r = result(
            rpc(QStringLiteral("tools/call"),
                { { QStringLiteral("name"), QStringLiteral("echo") },
                    { QStringLiteral("arguments"),
                        QJsonObject { { QStringLiteral("text"), QStringLiteral("hi") } } } }),
            m_worker);
        const QJsonObject res = r.value(QStringLiteral("result")).toObject();
        QCOMPARE(res.value(QStringLiteral("isError")).toBool(), false);
        QCOMPARE(res.value(QStringLiteral("content"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("text")),
            QStringLiteral("agent-1:hi"));

        // A worker cannot call a Thunderhead tool: it does not exist for it.
        r = result(rpc(QStringLiteral("tools/call"),
                       { { QStringLiteral("name"), QStringLiteral("manage") } }),
            m_worker);
        QCOMPARE(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
            -32602);

        // Tool errors are results with isError.
        r = result(rpc(QStringLiteral("tools/call"),
                       { { QStringLiteral("name"), QStringLiteral("manage") } }),
            m_thunderhead);
        QVERIFY(
            r.value(QStringLiteral("result")).toObject().value(QStringLiteral("isError")).toBool());

        r = result(rpc(QStringLiteral("nope/method")), m_worker);
        QCOMPARE(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
            -32601);
        r = result(rpc(QStringLiteral("ping")), m_worker);
        QVERIFY(r.contains(QStringLiteral("result")));
    }

    void refusesWhatItShould()
    {
        // No token, a wrong token, a revoked token.
        QCOMPARE(send(QJsonDocument(rpc(QStringLiteral("ping"))), {}).status, 401);
        QCOMPARE(
            send(QJsonDocument(rpc(QStringLiteral("ping"))), QStringLiteral("abc")).status, 401);
        const QString token = m_server->issueToken(QStringLiteral("agent-2"));
        QCOMPARE(send(QJsonDocument(rpc(QStringLiteral("ping"))), token).status, 200);
        m_server->revokeToken(token);
        QCOMPARE(send(QJsonDocument(rpc(QStringLiteral("ping"))), token).status, 401);

        // Wrong path; broken JSON.
        QCOMPARE(send(QJsonDocument(rpc(QStringLiteral("ping"))), m_worker, "/other").status, 404);
        QNetworkReply* reply = nullptr;
        {
            QNetworkRequest request(QUrl(m_server->url()));
            request.setHeader(
                QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            request.setRawHeader("Authorization", "Bearer " + m_worker.toLatin1());
            reply = m_net->post(request, QByteArray("{not json"));
            QSignalSpy finished(reply, &QNetworkReply::finished);
            QVERIFY(finished.wait(5000));
            QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 400);
            reply->deleteLater();
        }

        // GET (no server stream) is not allowed.
        const QByteArray get = rawExchange(m_server->port(),
            "GET /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(m_server->port())
                + "\r\nAuthorization: Bearer " + m_worker.toLatin1() + "\r\n\r\n");
        QVERIFY2(get.startsWith("HTTP/1.1 405"), get.constData());

        // DNS rebinding: a foreign Host or Origin is refused.
        const QByteArray body
            = QJsonDocument(rpc(QStringLiteral("ping"))).toJson(QJsonDocument::Compact);
        const QByteArray foreignHost = rawExchange(m_server->port(),
            "POST /mcp HTTP/1.1\r\nHost: evil.example:80\r\nAuthorization: Bearer "
                + m_worker.toLatin1() + "\r\nContent-Length: " + QByteArray::number(body.size())
                + "\r\n\r\n" + body);
        QVERIFY2(foreignHost.startsWith("HTTP/1.1 403"), foreignHost.constData());
        const QByteArray foreignOrigin = rawExchange(m_server->port(),
            "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(m_server->port())
                + "\r\nOrigin: https://evil.example\r\nAuthorization: Bearer " + m_worker.toLatin1()
                + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        QVERIFY2(foreignOrigin.startsWith("HTTP/1.1 403"), foreignOrigin.constData());
    }

    void notificationsBatchesAndFraming()
    {
        // A notification alone gets 202 and no body.
        QJsonObject note { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
            { QStringLiteral("method"), QStringLiteral("notifications/initialized") } };
        const Response accepted = send(QJsonDocument(note), m_worker);
        QCOMPARE(accepted.status, 202);
        QVERIFY(accepted.body.isEmpty());

        // A batch answers its requests in order.
        const QJsonArray batch { rpc(QStringLiteral("ping"), {}, 7), note,
            rpc(QStringLiteral("tools/call"),
                { { QStringLiteral("name"), QStringLiteral("echo") },
                    { QStringLiteral("arguments"),
                        QJsonObject { { QStringLiteral("text"), QStringLiteral("b") } } } },
                8) };
        const QJsonArray replies = send(QJsonDocument(batch), m_worker).json().array();
        QCOMPARE(replies.size(), 2);
        QCOMPARE(replies.at(0).toObject().value(QStringLiteral("id")).toInt(), 7);
        QCOMPARE(replies.at(1).toObject().value(QStringLiteral("id")).toInt(), 8);

        // Two requests on one keep-alive connection, the second one chunked.
        const QByteArray port = QByteArray::number(m_server->port());
        const QByteArray ping
            = QJsonDocument(rpc(QStringLiteral("ping"), {}, 1)).toJson(QJsonDocument::Compact);
        const QByteArray ping2
            = QJsonDocument(rpc(QStringLiteral("ping"), {}, 2)).toJson(QJsonDocument::Compact);
        const QByteArray head = "POST /mcp HTTP/1.1\r\nHost: localhost:" + port
            + "\r\nAuthorization: Bearer " + m_worker.toLatin1() + "\r\n";
        const QByteArray chunked = QByteArray::number(ping2.size() - 5, 16) + "\r\n"
            + ping2.left(ping2.size() - 5) + "\r\n5\r\n" + ping2.right(5) + "\r\n0\r\n\r\n";
        const QByteArray both = rawExchange(m_server->port(),
            head + "Content-Length: " + QByteArray::number(ping.size()) + "\r\n\r\n" + ping + head
                + "Transfer-Encoding: chunked\r\n\r\n" + chunked,
            2);
        QCOMPARE(both.count("HTTP/1.1 200 OK"), 2);
        QVERIFY(both.contains("\"id\":1"));
        QVERIFY(both.contains("\"id\":2"));
    }

    void slowCallsFinishLaterOrAreCancelled()
    {
        // Finishes later.
        QNetworkReply* reply = post(QJsonDocument(rpc(QStringLiteral("tools/call"),
                                        { { QStringLiteral("name"), QStringLiteral("slow") } })),
            m_worker);
        QTRY_VERIFY(m_slow);
        QVERIFY(!reply->isFinished());
        m_slow->finish(QStringLiteral("done at last"));
        QSignalSpy finished(reply, &QNetworkReply::finished);
        QVERIFY(reply->isFinished() || finished.wait(5000));
        QVERIFY(reply->readAll().contains("done at last"));
        reply->deleteLater();

        // The client goes away: the call is cancelled.
        m_slow = nullptr;
        reply = post(QJsonDocument(rpc(QStringLiteral("tools/call"),
                         { { QStringLiteral("name"), QStringLiteral("slow") } })),
            m_worker);
        QTRY_VERIFY(m_slow);
        QSignalSpy cancelled(m_slow.data(), &McpCall::cancelled);
        reply->abort();
        reply->deleteLater();
        QTRY_COMPARE(cancelled.size(), 1);

        // Revoking the token cancels its calls too.
        m_slow = nullptr;
        reply = post(QJsonDocument(rpc(QStringLiteral("tools/call"),
                         { { QStringLiteral("name"), QStringLiteral("slow") } })),
            m_worker);
        QTRY_VERIFY(m_slow);
        QSignalSpy cancelled2(m_slow.data(), &McpCall::cancelled);
        m_server->revokeToken(m_worker);
        QCOMPARE(cancelled2.size(), 1);
        QSignalSpy finished2(reply, &QNetworkReply::finished);
        QVERIFY(reply->isFinished() || finished2.wait(5000));
        QVERIFY(reply->readAll().contains("cancelled"));
        reply->deleteLater();

        // notifications/cancelled cancels a call by its request id.
        const QString token = m_server->issueToken(QStringLiteral("agent-3"));
        m_slow = nullptr;
        reply = post(QJsonDocument(rpc(QStringLiteral("tools/call"),
                         { { QStringLiteral("name"), QStringLiteral("slow") } }, 42)),
            token);
        QTRY_VERIFY(m_slow);
        QSignalSpy cancelled3(m_slow.data(), &McpCall::cancelled);
        const QJsonObject cancel { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
            { QStringLiteral("method"), QStringLiteral("notifications/cancelled") },
            { QStringLiteral("params"), QJsonObject { { QStringLiteral("requestId"), 42 } } } };
        QCOMPARE(send(QJsonDocument(cancel), token).status, 202);
        QCOMPARE(cancelled3.size(), 1);
        reply->deleteLater();
    }

    void configAndInProcessCalls()
    {
        const QJsonObject config = QJsonDocument::fromJson(m_server->clientConfig(m_worker))
                                       .object()
                                       .value(QStringLiteral("mcpServers"))
                                       .toObject()
                                       .value(QStringLiteral("thunderhead"))
                                       .toObject();
        QCOMPARE(config.value(QStringLiteral("type")).toString(), QStringLiteral("http"));
        QCOMPARE(config.value(QStringLiteral("url")).toString(), m_server->url());
        QCOMPARE(config.value(QStringLiteral("headers"))
                     .toObject()
                     .value(QStringLiteral("Authorization")),
            QStringLiteral("Bearer ") + m_worker);
        QCOMPARE(McpServer::qualifiedName(QStringLiteral("approve")),
            QStringLiteral("mcp__thunderhead__approve"));

        McpCall* call = m_server->call(*m_server->client(m_worker), QStringLiteral("echo"),
            { { QStringLiteral("text"), QStringLiteral("x") } });
        QVERIFY(call);
        QSignalSpy finished(call, &McpCall::finished);
        QVERIFY(finished.wait(2000));
        QCOMPARE(finished.first().at(0).toString(), QStringLiteral("agent-1:x"));
        QVERIFY(!m_server->call(*m_server->client(m_worker), QStringLiteral("manage"), {}));
    }

private:
    QPointer<McpCall> m_slow;
};

QTEST_MAIN(TestMcpServer)
#include "tst_mcpserver.moc"
