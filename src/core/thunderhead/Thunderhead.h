#pragma once

#include "core/runtime/TaskRun.h"
#include "core/thunderhead/ManagementTools.h"

#include <QObject>
#include <QPointer>

namespace thunderhead::core {

class ChatLog;
class McpServer;
class MessageBus;
class ProviderRegistry;
class TaskScheduler;
class ThunderheadSession;
struct HallwayEvent;

// The Thunderhead for one open workspace: its Claude Code session, the
// local MCP server with its management tools, the message bus, and the
// wiring that keeps it informed:
//
//  - a task that fails or is blocked wakes it, and so does one that finishes
//    unless a chained task starts after it (then it hears at the end of the
//    chain); a finished task's summary goes into the project's memory;
//  - before its first turn in a session, the local model servers are checked
//    and the result is part of that turn;
//  - an agent's message to the Thunderhead's room wakes it;
//  - messages between teams reach it as a digest with its next turn;
//  - a project memory getting close to its cap asks it to condense.
//
// Agents on Claude Code use the same MCP server (their permission prompts
// and messages), so the server starts with the workspace even before the
// Thunderhead itself runs.
class Thunderhead : public QObject {
    Q_OBJECT
public:
    static constexpr const char* kDefaultModel = "opus";
    static constexpr const char* kProviderId = "claude-code";

    // `context.bus` and `context.reportToUser` are filled in here.
    Thunderhead(ThunderheadContext context, QObject* parent = nullptr);
    ~Thunderhead() override;

    McpServer* mcpServer() const { return m_mcp; }
    MessageBus* bus() const { return m_bus; }
    ManagementTools* tools() const { return m_tools; }
    TaskScheduler* scheduler() const { return m_scheduler; }
    ThunderheadSession* session() const { return m_session; }
    ChatLog* chat() const;

    void setModel(const QString& model) { m_model = model; }
    QString model() const { return m_model; }

    void sendUserMessage(const QString& text);

    // The instructions the Thunderhead runs with.
    static QString charter(const QString& workspaceName);
    // <workspace>/thunderhead: its session id, charter and chat history.
    static QString workDirFor(const QString& workspaceDir);

private:
    void onRunEnded(
        const QString& agentId, const QString& taskId, RunOutcome outcome, const QString& summary);
    void onMessage(const HallwayEvent& event);
    void recordInMemory(const QString& roomId, const QString& entry);
    // Before the first turn of a session: are the local model servers the
    // agents use up, and do they have the agents' models?
    void checkModelServers(std::function<void()> then);

    ThunderheadContext m_ctx;
    McpServer* m_mcp = nullptr;
    MessageBus* m_bus = nullptr;
    ManagementTools* m_tools = nullptr;
    TaskScheduler* m_scheduler = nullptr;
    bool m_serversChecked = false; // this session
    ThunderheadSession* m_session = nullptr;
    QString m_model = QString::fromLatin1(kDefaultModel);
    QString m_token; // the running session's
};

} // namespace thunderhead::core
