#pragma once

#include "core/providers/ChatTypes.h"
#include "core/runtime/TaskRun.h"
#include "core/safety/Action.h"

#include <QPointer>

#include <functional>

namespace thunderhead::core {

class ChatCall;
class ChatProvider;
class ToolRuntime;

// A task run for a model-API agent (Ollama, PolyStrata, ...): the app runs
// the tool loop. Each turn sends the conversation and the agent's tools to
// the model; each tool call goes through the ToolRuntime (and so through the
// PermissionEnforcer); the run ends when the agent calls complete_task or
// block_task, or a limit is reached.
//
// On a provider billed per use, every call is checked against the agent's
// daily limit and the provider's daily budget first (asking you beyond
// them), and priced from the model catalog afterwards. A paid model with no
// price asks you once per run, since its spending cannot be counted.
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
    void send(const ChatRequest& request);
    void onReply(const ChatResult& result);
    void runToolAt(int index);
    void recordUsage(const ChatResult& result);
    // Calls `go` once spending on the next call is allowed (at once for
    // local and subscription providers); ends the run if you say no.
    void whenSpendingAllowed(const ChatRequest& request, std::function<void()> go);
    void askThen(const ActionRequest& action, const QString& reason,
        std::function<void(bool approved)> then);
    static qint64 approxTokens(const ChatRequest& request);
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
    bool m_unpricedApproved = false;
    qint64 m_lastInputEstimate = 0;
    QString m_approvalId; // while waiting for you
    OutputLineBuffer m_lines;
};

} // namespace thunderhead::core
