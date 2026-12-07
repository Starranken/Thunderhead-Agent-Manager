#pragma once

#include "core/spending/SpendLedger.h"
#include "core/thunderhead/ChatLog.h"

#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QTemporaryFile>
#include <QTimer>

#include <functional>
#include <memory>

namespace thunderhead::core {

class ActivityMonitor;

// The Thunderhead's mind: one long-lived Claude Code process, signed in with
// the user's own account, talking stream-json over stdin and stdout.
//
//  - It starts when you first write to it, and keeps its conversation across
//    app restarts (--session-id the first time, --resume afterwards).
//  - It has no built-in tools that touch files, commands or the web; its
//    only tools are the app's management tools over the local MCP server,
//    and anything else is refused without asking (--permission-mode dontAsk).
//  - It is driven by events, never polled: it gets a turn when you write, or
//    when something it must know about happens (a task finished, an agent
//    asked it something). Events that arrive close together share one turn,
//    and one turn finishes before the next begins.
class ThunderheadSession : public QObject {
    Q_OBJECT
public:
    enum class Status {
        Stopped, // not running (not started yet, stopped, or paused)
        Starting,
        Ready, // running, waiting for the next turn
        Busy, // working on a turn
        Error, // the last start or turn failed
    };
    Q_ENUM(Status)

    // How to start the process; asked for afresh at every start.
    struct Launch {
        QString command; // the Claude Code CLI ("" = claude on PATH)
        QString model; // e.g. "opus"
        QString charter; // appended to Claude Code's system prompt
        QByteArray mcpConfig; // --mcp-config JSON (holds a token)
        BillingKind billing = BillingKind::Subscription;
        QString providerId;
    };
    using Prepare = std::function<bool(Launch* launch, QString* error)>;

    static constexpr int kDefaultBatchMs = 3000;
    static constexpr int kUserBatchMs = 150;
    static constexpr int kMaxPendingEvents = 60;

    // `workDir` holds the session id, charter and chat history.
    ThunderheadSession(const QString& workDir, ActivityMonitor* monitor, SpendLedger* ledger,
        QObject* parent = nullptr);
    ~ThunderheadSession() override;

    void setPrepare(Prepare prepare) { m_prepare = std::move(prepare); }
    // Extra lines for the next turn (the hallway digest), pulled when a turn
    // is put together.
    void setDigestSource(std::function<QStringList()> source) { m_digest = std::move(source); }
    void setBatchDelay(int ms) { m_batchMs = ms; }
    // While held, no turn is sent (e.g. until model servers are checked);
    // releasing sends what is pending.
    void setHeld(bool held);

    Status status() const { return m_status; }
    QString statusText() const;
    bool isRunning() const;
    QString sessionId() const { return m_sessionId; }
    QString workDir() const { return m_workDir; }
    ChatLog* chat() { return &m_chat; }

    // You wrote something: it goes to the Thunderhead in its next turn
    // (starting the process if needed).
    void sendUserMessage(const QString& text);
    // Something happened. Shown in the chat and included in the next turn;
    // with `wake`, that turn comes soon (only while the session is in use:
    // events never start the process on their own before you have written).
    void notify(const QString& line, bool wake);
    // Ends the process (its conversation is kept for next time).
    void stop(const QString& why = {});
    // Forgets the conversation: the next message starts a new one.
    void newConversation();

    // Public for tests.
    static QStringList buildArguments(const Launch& launch, const QString& sessionId, bool resume,
        const QString& charterFile, const QString& mcpConfigFile);
    QString takeTurnText(); // what the next turn would send (and clears it)
    bool hasPendingTurn() const;

signals:
    void statusChanged(thunderhead::core::ThunderheadSession::Status status);
    void turnStarted();
    void turnFinished(bool ok);

private:
    bool ensureStarted();
    void scheduleTurn(int delayMs);
    void sendTurn();
    void onStdout();
    void handleEvent(const QJsonObject& event);
    void onFinished(int exitCode, QProcess::ExitStatus status);
    void setStatus(Status status, const QString& detail = {});
    void setMonitorState(int state, const QString& detail = {});
    void loadSessionFile();
    void saveSessionFile() const;
    void killProcess();

    QString m_workDir;
    QPointer<ActivityMonitor> m_monitor;
    QPointer<SpendLedger> m_ledger;
    ChatLog m_chat;
    Prepare m_prepare;
    std::function<QStringList()> m_digest;
    int m_batchMs = kDefaultBatchMs;

    Status m_status = Status::Stopped;
    QString m_statusDetail;
    QPointer<QProcess> m_process;
    std::unique_ptr<QTemporaryFile> m_mcpFile;
    Launch m_launch;
    QByteArray m_buffer;
    QByteArray m_stderr;

    QString m_sessionId;
    bool m_sessionStarted = false; // the CLI has this session saved: resume it
    bool m_resuming = false; // this process was started with --resume
    bool m_sawOutput = false; // this process has answered at least once
    bool m_retriedFresh = false;
    bool m_active = false; // you have written since it was last stopped
    bool m_busy = false;
    bool m_stopping = false;
    bool m_held = false;

    QStringList m_pendingUser;
    QStringList m_pendingEvents;
    int m_droppedEvents = 0;
    bool m_wakeRequested = false;
    QString m_lastTurn; // resent once if a resume fails
    QTimer m_turnTimer;
};

} // namespace thunderhead::core
