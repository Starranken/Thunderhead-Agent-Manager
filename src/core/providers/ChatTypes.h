#pragma once

// Provider-neutral chat types. Adapters translate these to and from each
// service's wire format (OpenAI chat completions today).

#include <QJsonObject>
#include <QList>
#include <QString>

namespace thunderhead::core {

struct ToolCall {
    QString id; // provider-assigned; echoed back with the result
    QString name;
    QString argumentsJson; // the raw JSON text the model produced

    bool operator==(const ToolCall&) const = default;
};

struct ChatMessage {
    enum class Role { System, User, Assistant, Tool };

    Role role = Role::User;
    QString content;
    QList<ToolCall> toolCalls; // Assistant messages that call tools
    QString toolCallId; // Tool messages: which call this answers

    static ChatMessage system(const QString& text) { return { Role::System, text, {}, {} }; }
    static ChatMessage user(const QString& text) { return { Role::User, text, {}, {} }; }
    static ChatMessage toolResult(const QString& callId, const QString& text)
    {
        return { Role::Tool, text, {}, callId };
    }
};

// A tool the model may call. `parameters` is a JSON Schema object.
struct ToolSpec {
    QString name;
    QString description;
    QJsonObject parameters;
};

struct ChatRequest {
    QString model; // empty: the provider's default
    QList<ChatMessage> messages;
    QList<ToolSpec> tools;
    int maxTokens = 4096;
};

struct ChatUsage {
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    bool reported = false; // false if the server did not say
};

struct ChatResult {
    QString text; // the assistant's visible reply
    QList<ToolCall> toolCalls;
    QString finishReason; // "stop", "tool_calls", "length", ...
    QString model; // as reported by the server
    ChatUsage usage;
};

} // namespace thunderhead::core
