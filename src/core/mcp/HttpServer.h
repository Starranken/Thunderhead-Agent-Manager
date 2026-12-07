#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>

#include <functional>
#include <utility>

class QTimer;

namespace thunderhead::core {

struct HttpRequest {
    QByteArray method; // "POST", "GET", ...
    QByteArray path; // without the query string
    QHash<QByteArray, QByteArray> headers; // names in lower case
    QByteArray body;

    QByteArray header(const char* name) const { return headers.value(QByteArray(name)); }
};

struct HttpResponse {
    HttpResponse() = default;
    HttpResponse(int s, QByteArray type, QByteArray content)
        : status(s)
        , contentType(std::move(type))
        , body(std::move(content))
    {
    }

    int status = 200;
    QByteArray contentType = "application/json";
    QByteArray body;
    QList<std::pair<QByteArray, QByteArray>> extraHeaders;
};

// A request waiting for its answer. The handler may answer at once or much
// later (a tool call waiting for the user's approval); if the client goes
// away first, closed() is emitted and respond() does nothing.
class HttpExchange : public QObject {
    Q_OBJECT
public:
    const HttpRequest& request() const { return m_request; }
    bool isOpen() const { return !m_done && m_socket; }
    void respond(const HttpResponse& response);

signals:
    void closed(); // the client disconnected before an answer was sent

private:
    friend class HttpServer;
    HttpExchange(const HttpRequest& request, QTcpSocket* socket, QObject* parent);

    HttpRequest m_request;
    QPointer<QTcpSocket> m_socket;
    bool m_done = false;
    bool m_keepAlive = true;
};

// A small HTTP/1.1 server for the local MCP endpoint. It listens on
// 127.0.0.1 only, refuses connections from anywhere else, and reads one
// request at a time per connection (keep-alive supported, Content-Length or
// chunked bodies, size limits on headers and bodies). It is deliberately
// minimal: no TLS, no compression, no pipelining.
class HttpServer : public QObject {
    Q_OBJECT
public:
    static constexpr qsizetype kMaxHeaderBytes = 16 * 1024;
    static constexpr qsizetype kMaxBodyBytes = 4 * 1024 * 1024;
    static constexpr int kMaxConnections = 64;
    static constexpr int kIdleTimeoutMs = 10 * 60 * 1000;

    using Handler = std::function<void(HttpExchange* exchange)>;

    explicit HttpServer(QObject* parent = nullptr);
    ~HttpServer() override;

    // Listens on 127.0.0.1 at `port` (0 = any free port).
    bool listen(quint16 port = 0);
    void close();
    bool isListening() const { return m_server.isListening(); }
    quint16 port() const { return m_server.serverPort(); }

    // Called for every complete request. The exchange belongs to the
    // server; it is deleted after it is answered or its client disconnects.
    void setHandler(Handler handler) { m_handler = std::move(handler); }

private:
    friend class HttpExchange;
    struct Connection;
    void onNewConnection();
    void onReadyRead(QTcpSocket* socket);
    void onDisconnected(QTcpSocket* socket);
    // Parses one request out of the connection's buffer. Returns false while
    // incomplete; sets *error (an HTTP status) for a bad request.
    bool parseRequest(Connection& c, HttpRequest* request, int* error);
    void dispatch(QTcpSocket* socket, const HttpRequest& request);
    void finishExchange(QTcpSocket* socket);
    static void writeResponse(QTcpSocket* socket, const HttpResponse& response, bool keepAlive);

    QTcpServer m_server;
    Handler m_handler;
    QHash<QTcpSocket*, Connection*> m_connections;
};

} // namespace thunderhead::core
