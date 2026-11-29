#pragma once

#include "core/providers/ChatTypes.h"
#include "core/runtime/TaskRun.h"

#include <QPointer>

namespace thunderhead::core {

class ChatCall;
class ChatProvider;
class ToolRuntime;

// A task run for a model-API agent (Ollama, PolyStrata, ...): the app runs
// the tool loop. Each turn sends the conversation and the agent's tools to
// the model; each tool call goes through the ToolRuntime (and so through the
// PermissionEnforcer); the run ends when the agent calls complete_task or
// block_task, or a limit is reached.
class AgentRun : public TaskRun {
    Q_OBJECT
public:
    static constexpr int kMaxTurns = 40;
    static constexpr int kMaxNudges = 2; // replies without a tool call before giving up

    AgentRun(const RunSetup& setup, ChatProvider* provider, ToolRuntime* tools,
        QObject* parent = nullptr);
    ~AgentRun() override;

    void start() override;
    int turns() const { return m_turns; }

protected:
    void halt() override;

private:
    void nextTurn();
    void onReply(const ChatResult& result);
    void runToolAt(int index);
    void recordUsage(const ChatResult& result) const;
    QString describeCall(const ToolCall& call) const;

    QPointer<ChatProvider> m_provider;
    QPointer<ToolRuntime> m_tools;
    QPointer<ChatCall> m_call;
    QList<ChatMessage> m_messages;
    QList<ToolSpec> m_specs;
    QList<ToolCall> m_pendingCalls;
    QString m_workingDir;
    QString m_roomId;
    QString m_model;
    int m_turns = 0;
    int m_nudges = 0;
    OutputLineBuffer m_lines;
};

} // namespace thunderhead::core
