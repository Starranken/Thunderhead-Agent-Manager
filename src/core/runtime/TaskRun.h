#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>

namespace thunderhead::core {

class ActivityMonitor;
class McpServer;
class SpendLedger;
class Workspace;
struct Agent;
struct Room;
struct Task;

// How a run on a task ended.
enum class RunOutcome {
    Completed, // the agent finished the task
    Blocked, // the agent could not finish, and said why
    Failed, // something went wrong (provider unreachable, crashed, ...)
    Stopped, // the user (or a pause) stopped it
};

QString displayName(RunOutcome outcome);

// What every run needs from the app.
struct RunSetup {
    Workspace* workspace = nullptr;
    QString workspaceDir; // for the project memory file
    ActivityMonitor* monitor = nullptr;
    SpendLedger* ledger = nullptr;
    QString agentId;
    QString taskId;
    // The local MCP server, for Claude Code agents' permission prompts and
    // messages (null: none, and those agents cannot ask).
    McpServer* mcp = nullptr;
    // Hallway messages waiting in the task's room, handed to the agent.
    QStringList inbox;
};

// One agent working on one task, start to finish. Subclasses drive a
// particular kind of provider; all report progress to the activity monitor
// and end with ended(), exactly once.
class TaskRun : public QObject {
    Q_OBJECT
public:
    TaskRun(const RunSetup& setup, QObject* parent = nullptr);

    QString agentId() const { return m_setup.agentId; }
    QString taskId() const { return m_setup.taskId; }
    bool hasEnded() const { return m_ended; }

    virtual void start() = 0;
    // Stops the run; ended(Stopped) follows unless it already ended.
    void stop(const QString& why);

signals:
    void ended(thunderhead::core::RunOutcome outcome, const QString& summary);

protected:
    // Called once, before ended() is emitted: release whatever is running.
    virtual void halt() = 0;
    void end(RunOutcome outcome, const QString& summary);

    const RunSetup& setup() const { return m_setup; }
    void output(const QString& text) const; // to the inspector
    void setState(int state, const QString& detail = {}) const; // an AgentState

private:
    RunSetup m_setup;
    bool m_ended = false;
};

// The instructions every agent gets, whatever its provider.
namespace TaskPrompt {
// `messaging`: the agent has send_message and ask_thunderhead.
QString system(const Workspace& workspace, const QString& workspaceDir, const Agent& agent,
    const Room& room, bool viaClaudeCode, bool messaging = false);
// The task, followed by any messages that arrived in the room.
QString task(const Task& task, const QStringList& inbox = {});
} // namespace TaskPrompt

// Collects streamed text and hands it on as whole lines.
class OutputLineBuffer {
public:
    explicit OutputLineBuffer(std::function<void(const QString&)> sink);
    void append(const QString& text);
    void flush();

private:
    std::function<void(const QString&)> m_sink;
    QString m_partial;
};

} // namespace thunderhead::core
