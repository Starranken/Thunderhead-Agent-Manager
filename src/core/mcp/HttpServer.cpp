#include "core/mcp/HttpServer.h"

#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>

namespace thunderhead::core {

namespace {

QByteArray reasonPhrase(int status)
{
    switch (status) {
    case 100:
        return "Continue";
    case 200:
        return "OK";
    case 202:
        return "Accepted";
    case 204:
        return "No Content";
    case 400:
        return "Bad Request";
    case 401:
        return "Unauthorized";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 411:
        return "Length Required";
    case 413:
        return "Payload Too Large";
    case 431:
        return "Request Header Fields Too Large";
    case 500:
        return "Internal Server Error";
    default:
        return "Status";
    }
}

// Decodes a chunked body that starts at `start`. Returns 1 when complete
// (body in *out, bytes used up to the end of the trailers in *end), 0 when
// more data is needed, -1 when it is malformed or too large.
int decodeChunked(const QByteArray& data, qsizetype start, QByteArray* out, qsizetype* end)
{
    qsizetype pos = start;
    out->clear();
    for (;;) {
        const qsizetype lineEnd = data.indexOf("\r\n", pos);
        if (lineEnd < 0)
            return data.size() - pos > 64 ? -1 : 0;
        QByteArray sizeText = data.mid(pos, lineEnd - pos);
        if (const qsizetype semi = sizeText.indexOf(';'); semi >= 0)
            sizeText.truncate(semi); // chunk extensions are ignored
        bool ok = false;
        const qint64 size = sizeText.trimmed().toLongLong(&ok, 16);
        if (!ok || size < 0 || size > HttpServer::kMaxBodyBytes)
            return -1;
        pos = lineEnd + 2;
        if (size == 0) {
            // Trailers (ignored), ending with an empty line.
            for (;;) {
                const qsizetype trailerEnd = data.indexOf("\r\n", pos);
                if (trailerEnd < 0)
                    return 0;
                const bool empty = trailerEnd == pos;
                pos = trailerEnd + 2;
                if (empty) {
                    *end = pos;
                    return 1;
                }
            }
        }
        if (data.size() < pos + size + 2)
            return 0;
        out->append(data.mid(pos, size));
        if (out->size() > HttpServer::kMaxBodyBytes)
            return -1;
        if (data.mid(pos + size, 2) != "\r\n")
            return -1;
        pos += size + 2;
    }
}

} // namespace

// ------------------------------------------------------------------ Exchange

struct HttpServer::Connection {
    QByteArray buffer;
    QPointer<HttpExchange> exchange; // the request being answered
    QTimer* idle = nullptr;
    bool sentContinue = false;
};

HttpExchange::HttpExchange(const HttpRequest& request, QTcpSocket* socket, QObject* parent)
    : QObject(parent)
    , m_request(request)
    , m_socket(socket)
{
}

void HttpExchange::respond(const HttpResponse& response)
{
    if (m_done)
        return;
    m_done = true;
    if (m_socket) {
        auto* server = qobject_cast<HttpServer*>(parent());
        HttpServer::writeResponse(m_socket, response, m_keepAlive);
        if (server)
            server->finishExchange(m_socket);
    }
    deleteLater();
}

// ------------------------------------------------------------------ Server

HttpServer::HttpServer(QObject* parent)
    : QObject(parent)
{
    m_server.setMaxPendingConnections(kMaxConnections);
    connect(&m_server, &QTcpServer::newConnection, this, &HttpServer::onNewConnection);
}

HttpServer::~HttpServer()
{
    close();
}

bool HttpServer::listen(quint16 port)
{
    return m_server.listen(QHostAddress::LocalHost, port);
}

void HttpServer::close()
{
    m_server.close();
    const QList<QTcpSocket*> sockets = m_connections.keys();
    for (QTcpSocket* socket : sockets) {
        socket->disconnect(this);
        onDisconnected(socket);
        socket->abort();
        socket->deleteLater();
    }
}

void HttpServer::onNewConnection()
{
    while (QTcpSocket* socket = m_server.nextPendingConnection()) {
        // Bound to 127.0.0.1, but check anyway: nothing off this machine.
        if (!socket->peerAddress().isLoopback() || m_connections.size() >= kMaxConnections) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        auto* c = new Connection;
        c->idle = new QTimer(socket);
        c->idle->setSingleShot(true);
        c->idle->setInterval(kIdleTimeoutMs);
        connect(c->idle, &QTimer::timeout, socket, [this, socket] {
            Connection* conn = m_connections.value(socket);
            if (!conn)
                return;
            if (!conn->exchange)
                socket->disconnectFromHost(); // idle keep-alive connection
            else
                conn->idle->start(); // a long request is still being answered
        });
        c->idle->start();
        m_connections.insert(socket, c);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onReadyRead(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            onDisconnected(socket);
            socket->deleteLater();
        });
    }
}

void HttpServer::onDisconnected(QTcpSocket* socket)
{
    Connection* c = m_connections.take(socket);
    if (!c)
        return;
    if (c->exchange && c->exchange->isOpen()) {
        HttpExchange* exchange = c->exchange;
        exchange->m_done = true;
        emit exchange->closed();
        exchange->deleteLater();
    }
    delete c;
}

void HttpServer::onReadyRead(QTcpSocket* socket)
{
    Connection* c = m_connections.value(socket);
    if (!c)
        return;
    c->buffer += socket->readAll();
    c->idle->start();
    if (c->exchange)
        return; // one request at a time; the rest waits in the buffer
    if (c->buffer.size() > kMaxHeaderBytes + kMaxBodyBytes + 1024) {
        writeResponse(socket, { 413, "text/plain", "Too large" }, false);
        return;
    }

    HttpRequest request;
    int error = 0;
    if (!parseRequest(*c, &request, &error)) {
        if (error != 0)
            writeResponse(socket, { error, "text/plain", reasonPhrase(error) }, false);
        return;
    }
    dispatch(socket, request);
}

bool HttpServer::parseRequest(Connection& c, HttpRequest* request, int* error)
{
    const qsizetype headerEnd = c.buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        if (c.buffer.size() > kMaxHeaderBytes)
            *error = 431;
        return false;
    }
    if (headerEnd > kMaxHeaderBytes) {
        *error = 431;
        return false;
    }
    const QList<QByteArray> lines = c.buffer.left(headerEnd).split('\n');
    const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
    if (requestLine.size() != 3 || !requestLine.at(2).startsWith("HTTP/1.")) {
        *error = 400;
        return false;
    }
    request->method = requestLine.at(0);
    QByteArray target = requestLine.at(1);
    if (const qsizetype q = target.indexOf('?'); q >= 0)
        target.truncate(q);
    request->path = target;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0) {
            *error = 400;
            return false;
        }
        const QByteArray name = line.left(colon).trimmed().toLower();
        const QByteArray value = line.mid(colon + 1).trimmed();
        if (request->headers.contains(name))
            request->headers[name] += ", " + value;
        else
            request->headers.insert(name, value);
    }

    const qsizetype bodyStart = headerEnd + 4;
    qsizetype consumed = bodyStart;
    if (request->header("transfer-encoding").toLower().contains("chunked")) {
        const int result = decodeChunked(c.buffer, bodyStart, &request->body, &consumed);
        if (result < 0) {
            *error = 400;
            return false;
        }
        if (result == 0)
            return false;
    } else if (request->headers.contains("content-length")) {
        bool ok = false;
        const qint64 length = request->header("content-length").toLongLong(&ok);
        if (!ok || length < 0) {
            *error = 400;
            return false;
        }
        if (length > kMaxBodyBytes) {
            *error = 413;
            return false;
        }
        if (c.buffer.size() < bodyStart + length) {
            // Some clients wait for permission before sending a large body.
            if (!c.sentContinue && request->header("expect").toLower() == "100-continue") {
                c.sentContinue = true;
                if (QTcpSocket* socket = m_connections.key(&c))
                    socket->write("HTTP/1.1 100 Continue\r\n\r\n");
            }
            return false;
        }
        request->body = c.buffer.mid(bodyStart, length);
        consumed = bodyStart + length;
    } else if (request->method == "POST" || request->method == "PUT") {
        *error = 411;
        return false;
    }
    c.buffer.remove(0, consumed);
    c.sentContinue = false;
    return true;
}

void HttpServer::dispatch(QTcpSocket* socket, const HttpRequest& request)
{
    Connection* c = m_connections.value(socket);
    auto* exchange = new HttpExchange(request, socket, this);
    const QByteArray connection = request.header("connection").toLower();
    exchange->m_keepAlive = !connection.contains("close");
    c->exchange = exchange;
    if (m_handler)
        m_handler(exchange);
    else
        exchange->respond({ 404, "text/plain", "Not Found" });
}

void HttpServer::finishExchange(QTcpSocket* socket)
{
    Connection* c = m_connections.value(socket);
    if (!c)
        return;
    c->exchange = nullptr;
    // A further request may already be waiting in the buffer.
    if (!c->buffer.isEmpty())
        QTimer::singleShot(0, socket, [this, socket] { onReadyRead(socket); });
}

void HttpServer::writeResponse(QTcpSocket* socket, const HttpResponse& response, bool keepAlive)
{
    QByteArray head = "HTTP/1.1 " + QByteArray::number(response.status) + ' '
        + reasonPhrase(response.status) + "\r\n";
    if (!response.contentType.isEmpty() && response.status != 204)
        head += "Content-Type: " + response.contentType + "\r\n";
    head += "Content-Length: " + QByteArray::number(response.body.size()) + "\r\n";
    head += "Cache-Control: no-store\r\n";
    for (const auto& [name, value] : response.extraHeaders)
        head += name + ": " + value + "\r\n";
    head += keepAlive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    head += "\r\n";
    socket->write(head + response.body);
    if (!keepAlive)
        socket->disconnectFromHost();
}

} // namespace thunderhead::core
