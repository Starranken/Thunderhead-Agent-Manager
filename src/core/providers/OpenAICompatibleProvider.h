#pragma once

#include "core/providers/ChatProvider.h"

#include <QNetworkAccessManager>

class QNetworkReply;

namespace thunderhead::core {

// Any server speaking the OpenAI chat-completions API: Ollama, PolyStrata,
// LM Studio, llama.cpp, OpenAI itself, xAI, ... Requests stream (SSE), so
// text appears as it is written, and tool calls are assembled from their
// streamed fragments.
class OpenAICompatibleProvider : public ChatProvider {
    Q_OBJECT
public:
    explicit OpenAICompatibleProvider(const ProviderConfig& config, QObject* parent = nullptr);

    // Kept in memory only; read from the secret store by whoever creates us.
    void setApiKey(const QString& key) { m_apiKey = key; }

    void listModels(ModelsCallback done) override;

    // How long a response may go silent before it is abandoned. Local models
    // can take minutes to load, so this is generous.
    static constexpr int kIdleTimeoutMs = 5 * 60 * 1000;

    // Wire format helpers, public for tests.
    static QJsonObject requestBody(const ChatRequest& request, const QString& fallbackModel);
    QNetworkRequest makeRequest(const QString& path) const;

protected:
    ChatCall* createCall(const ChatRequest& request) override;

private:
    friend class OpenAIChatCall;
    QNetworkAccessManager m_network;
    QString m_apiKey;
};

} // namespace thunderhead::core
