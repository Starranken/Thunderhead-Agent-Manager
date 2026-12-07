#pragma once

#include "core/providers/ChatProvider.h"

#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>

#include <functional>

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
    void setApiKey(const QString& key);

    // Where the API key comes from when the provider has one saved: asked
    // for before the first request, and again after kKeyCacheMs (so a key
    // you replace is picked up). The key stays in memory only.
    using KeyCallback = std::function<void(bool ok, const QString& key, const QString& error)>;
    using KeyLoader = std::function<void(KeyCallback done)>;
    void setKeyLoader(KeyLoader loader) { m_keyLoader = std::move(loader); }
    static constexpr int kKeyCacheMs = 10 * 60 * 1000;
    // Runs `then` once the key (if any is needed) is at hand; `error` says
    // why not otherwise (no key saved, the keychain refused).
    void withKey(std::function<void(const QString& error)> then);

    // The answer to GET /models, with enough detail to tell "not running"
    // from "loading" from "key refused".
    struct ModelsReply {
        QStringList models;
        int httpStatus = 0; // 0: no HTTP answer
        QNetworkReply::NetworkError networkError = QNetworkReply::NoError;
        QString error; // empty on success
        bool keyMissing = false;
    };
    void fetchModels(int timeoutMs, std::function<void(const ModelsReply& reply)> done);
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
    KeyLoader m_keyLoader;
    QDateTime m_keyLoadedAt; // invalid: not loaded
    bool m_keyLoading = false;
    QList<std::function<void(const QString&)>> m_keyWaiters;
};

} // namespace thunderhead::core
