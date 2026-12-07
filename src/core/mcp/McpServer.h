#pragma once

#include "core/mcp/HttpServer.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>

#include <functional>

namespace thunderhead::core {

// Who may see a tool.
enum class McpAudience {
    Thunderhead = 1, // management tools
    Worker = 2, // tools for agents running on Claude Code
    Both = 3,
};

// A process connected to the server: the Thunderhead, or one agent's run.
struct McpClient {
    QString token;
    QString agentId; // Workspace::thunderheadRoomId() for the Thunderhead
    bool isThunderhead() const;
};

// One tool call. The handler finishes it, at once or later; if the caller
// goes away first (its process ended, the connection closed, it sent a
// cancellation) cancelled() is emitted and finishing does nothing. The call
// is deleted soon after either.
class McpCall : public QObject {
    Q_OBJECT
public:
    const McpClient& client() const { return m_client; }
    const QString& tool() const { return m_tool; }
    const QJsonObject& arguments() const { return m_arguments; }
    bool isFinished() const { return m_finished; }

    void finish(const QString& text, bool isError = false);
    void fail(const QString& text) { finish(text, true); }
    // Cancels the call (the caller gave up). Used by the server; public for tests.
    void cancel();

signals:
    void finished(const QString& text, bool isError);
    void cancelled();

private:
    friend class McpServer;
    McpCall(const McpClient& client, const QString& tool, const QJsonObject& arguments,
        QObject* parent);

    McpClient m_client;
    QString m_tool;
    QJsonObject m_arguments;
    bool m_finished = false;
};

struct McpTool {
    QString name;
    QString description;
    QJsonObject inputSchema;
    McpAudience audience = McpAudience::Thunderhead;
    std::function<void(McpCall* call)> handler;
};

// The app's local MCP server (Model Context Protocol, Streamable HTTP
// transport, JSON responses only). Claude Code processes connect to it
// through a generated --mcp-config:
//
//  - it listens on 127.0.0.1 on a random port, and checks the Host and
//    Origin headers against DNS rebinding;
//  - every client gets its own random bearer token, which says who it is
//    (the Thunderhead, or a particular agent) and so which tools it sees;
//    tokens end with the process that used them;
//  - tool calls may take as long as they need (an approval waits for the
//    user); a client that disconnects cancels its calls.
//
// Methods: initialize, ping, tools/list, tools/call, and notifications
// (including notifications/cancelled). Nothing else is offered.
class McpServer : public QObject {
    Q_OBJECT
public:
    static constexpr const char* kServerName = "thunderhead";
    static constexpr const char* kPath = "/mcp";

    explicit McpServer(QObject* parent = nullptr);
    ~McpServer() override;

    bool start(QString* error = nullptr);
    void stop();
    bool isRunning() const { return m_http.isListening(); }
    quint16 port() const { return m_http.port(); }
    QString url() const;

    // A new token for a client. Revoking it cancels the client's calls.
    QString issueToken(const QString& agentId);
    void revokeToken(const QString& token);
    const McpClient* client(const QString& token) const;

    // The JSON for Claude Code's --mcp-config, connecting to this server
    // with `token`. It holds the token: write it only to a private file.
    QByteArray clientConfig(const QString& token) const;
    // Claude Code's name for one of this server's tools: "mcp__thunderhead__<name>".
    static QString qualifiedName(const QString& tool);

    void addTool(const McpTool& tool);
    QList<McpTool> toolsFor(const McpClient& client) const;
    bool hasTool(const QString& name) const;

    // Calls a tool in-process, as `client` would over HTTP (tests, and the
    // app calling its own tools). Returns the call (owned by the server), or
    // nullptr if the tool is unknown or hidden from this client.
    McpCall* call(const McpClient& client, const QString& tool, const QJsonObject& arguments);

    // The protocol version to answer with, given the client's.
    static QString negotiateVersion(const QString& requested);

signals:
    void toolCalled(const QString& agentId, const QString& tool);

private:
    struct Batch;
    void onRequest(HttpExchange* exchange);
    // Handles one JSON-RPC message. Returns false for notifications (no reply).
    bool handleMessage(const McpClient& client, const QJsonObject& message,
        const std::shared_ptr<Batch>& batch, qsizetype slot);
    void completeSlot(
        const std::shared_ptr<Batch>& batch, qsizetype slot, const QJsonObject& answer);
    void respondIfComplete(const std::shared_ptr<Batch>& batch);
    bool hostAllowed(const HttpRequest& request) const;

    HttpServer m_http;
    QHash<QString, McpClient> m_clients; // by token
    QList<McpTool> m_tools;
    // Calls in flight per client, by JSON-RPC id, for cancellation.
    QHash<QString, QHash<QString, QPointer<McpCall>>> m_inFlight;
};

} // namespace thunderhead::core
