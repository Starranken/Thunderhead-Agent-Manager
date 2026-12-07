#pragma once

// A tiny scripted stand-in for an OpenAI-compatible server (Ollama,
// PolyStrata, ...). Each POST /v1/chat/completions takes the next scripted
// reply; GET /v1/models lists models. Requests are recorded for assertions.

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QQueue>
#include <QTcpServer>
#include <QTcpSocket>

#include <functional>

class FakeChatServer : public QObject {
public:
    struct Reply {
        int status = 200;
        QList<QByteArray> sse; // "data:" payloads, each a JSON object
        QByteArray body; // for non-200 replies
    };

    FakeChatServer()
    {
        m_server.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = m_server.nextPendingConnection()) {
                QObject::connect(
                    socket, &QTcpSocket::readyRead, this, [this, socket] { onData(socket); });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }

    QString baseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1/v1").arg(m_server.serverPort());
    }

    void enqueue(const Reply& reply) { m_replies.enqueue(reply); }
    // When holding, replies wait until release() (to test queueing).
    void setHolding(bool holding)
    {
        m_holding = holding;
        if (!holding)
            release();
    }
    void release()
    {
        while (!m_held.isEmpty()) {
            QPointer<QTcpSocket> s = m_held.dequeue();
            if (s)
                respond(s);
        }
    }
    void setModels(const QStringList& models) { m_models = models; }
    // GET /models answers with this status (200: the list).
    int modelsStatus = 200;
    // Ollama's POST /api/show, by model name.
    QHash<QString, QJsonObject> showReplies;

    QList<QJsonObject> requests; // chat request bodies, in order
    QList<QByteArray> authorizations; // Authorization header of every request
    int modelListings = 0; // GET /models requests
    int open = 0; // chat requests being handled now
    int maxOpen = 0; // most at once

    // ---- Building replies
    static QByteArray chunk(const QJsonObject& delta, const QString& finish = {})
    {
        QJsonObject choice { { QStringLiteral("index"), 0 }, { QStringLiteral("delta"), delta } };
        if (!finish.isEmpty())
            choice.insert(QStringLiteral("finish_reason"), finish);
        return QJsonDocument(
            QJsonObject { { QStringLiteral("model"), QStringLiteral("fake-model") },
                { QStringLiteral("choices"), QJsonArray { choice } } })
            .toJson(QJsonDocument::Compact);
    }
    static QByteArray usage(int in, int out)
    {
        return QJsonDocument(QJsonObject { { QStringLiteral("choices"), QJsonArray() },
                                 { QStringLiteral("usage"),
                                     QJsonObject { { QStringLiteral("prompt_tokens"), in },
                                         { QStringLiteral("completion_tokens"), out } } } })
            .toJson(QJsonDocument::Compact);
    }
    // A text reply streamed in small pieces.
    static Reply text(const QString& text, int in = 10, int out = 5)
    {
        Reply r;
        for (qsizetype i = 0; i < text.size(); i += 4)
            r.sse << chunk({ { QStringLiteral("content"), text.mid(i, 4) } });
        r.sse << chunk({}, QStringLiteral("stop")) << usage(in, out);
        return r;
    }
    // One tool call, its arguments streamed in fragments.
    static Reply toolCall(
        const QString& id, const QString& name, const QJsonObject& args, int in = 20, int out = 8)
    {
        Reply r;
        const QString json = QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact));
        r.sse << chunk({ { QStringLiteral("tool_calls"),
            QJsonArray { QJsonObject { { QStringLiteral("index"), 0 }, { QStringLiteral("id"), id },
                { QStringLiteral("type"), QStringLiteral("function") },
                { QStringLiteral("function"),
                    QJsonObject { { QStringLiteral("name"), name },
                        { QStringLiteral("arguments"), QString() } } } } } } });
        for (qsizetype i = 0; i < json.size(); i += 7) {
            r.sse << chunk({ { QStringLiteral("tool_calls"),
                QJsonArray { QJsonObject { { QStringLiteral("index"), 0 },
                    { QStringLiteral("function"),
                        QJsonObject { { QStringLiteral("arguments"), json.mid(i, 7) } } } } } } });
        }
        r.sse << chunk({}, QStringLiteral("tool_calls")) << usage(in, out);
        return r;
    }
    static Reply error(int status, const QString& message)
    {
        Reply r;
        r.status = status;
        r.body = QJsonDocument(QJsonObject { { QStringLiteral("error"),
                                   QJsonObject { { QStringLiteral("message"), message } } } })
                     .toJson(QJsonDocument::Compact);
        return r;
    }

private:
    void onData(QTcpSocket* socket)
    {
        QByteArray& buffer = m_buffers[socket];
        buffer += socket->readAll();
        const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return;
        const QByteArray header = buffer.left(headerEnd);
        qsizetype length = 0;
        for (const QByteArray& line : header.split('\n')) {
            if (line.toLower().startsWith("content-length:"))
                length = line.mid(15).trimmed().toLongLong();
        }
        if (buffer.size() < headerEnd + 4 + length)
            return; // body not complete yet
        const QByteArray body = buffer.mid(headerEnd + 4, length);
        const QByteArray requestLine = header.left(header.indexOf('\r'));
        m_buffers.remove(socket);
        QByteArray auth;
        for (const QByteArray& line : header.split('\n')) {
            if (line.toLower().startsWith("authorization:"))
                auth = line.mid(14).trimmed();
        }
        authorizations << auth;

        if (requestLine.contains("/api/show")) {
            const QString model
                = QJsonDocument::fromJson(body).object().value(QStringLiteral("model")).toString();
            if (!showReplies.contains(model)) {
                write(socket, 404, "application/json", R"({"error":"model not found"})");
                return;
            }
            write(socket, 200, "application/json",
                QJsonDocument(showReplies.value(model)).toJson(QJsonDocument::Compact));
            return;
        }
        if (requestLine.startsWith("GET") && requestLine.contains("/models")) {
            ++modelListings;
            if (modelsStatus != 200) {
                write(socket, modelsStatus, "application/json", R"({"error":{"message":"nope"}})");
                return;
            }
            QJsonArray data;
            for (const QString& m : std::as_const(m_models))
                data.append(QJsonObject { { QStringLiteral("id"), m } });
            write(socket, 200, "application/json",
                QJsonDocument(QJsonObject { { QStringLiteral("data"), data } })
                    .toJson(QJsonDocument::Compact));
            return;
        }
        requests << QJsonDocument::fromJson(body).object();
        ++open;
        maxOpen = qMax(maxOpen, open);
        if (m_holding)
            m_held.enqueue(socket);
        else
            respond(socket);
    }

    void respond(QTcpSocket* socket)
    {
        --open;
        if (m_replies.isEmpty()) {
            write(socket, 500, "application/json", R"({"error":{"message":"no scripted reply"}})");
            return;
        }
        const Reply reply = m_replies.dequeue();
        if (reply.status != 200) {
            write(socket, reply.status, "application/json", reply.body);
            return;
        }
        QByteArray stream;
        for (const QByteArray& payload : reply.sse)
            stream += "data: " + payload + "\n\n";
        stream += "data: [DONE]\n\n";
        write(socket, 200, "text/event-stream", stream);
    }

    static void write(QTcpSocket* socket, int status, const char* type, const QByteArray& body)
    {
        socket->write("HTTP/1.1 " + QByteArray::number(status) + (status == 200 ? " OK" : " Error")
            + "\r\nContent-Type: " + type + "\r\nContent-Length: " + QByteArray::number(body.size())
            + "\r\nConnection: close\r\n\r\n" + body);
        socket->disconnectFromHost();
    }

    QTcpServer m_server;
    QQueue<Reply> m_replies;
    QHash<QTcpSocket*, QByteArray> m_buffers;
    QQueue<QPointer<QTcpSocket>> m_held;
    QStringList m_models;
    bool m_holding = false;
};
