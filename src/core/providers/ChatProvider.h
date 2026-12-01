#pragma once

#include "core/providers/ChatTypes.h"
#include "core/providers/ProviderRegistry.h"

#include <QObject>
#include <QPointer>
#include <QQueue>

#include <functional>

namespace thunderhead::core {

// One request to a model, in flight. Emits textDelta() as the reply streams
// in, then exactly one of finished() or failed(). Deletes itself later after
// either; hold a QPointer if you keep it.
class ChatCall : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    bool isQueued() const { return m_queued; }
    bool isDone() const { return m_done; }

    // Stops the request. failed("cancelled") follows unless it already ended.
    void cancel();

signals:
    void queued(); // waiting for a free slot at the provider
    void started();
    void textDelta(const QString& text);
    void finished(const thunderhead::core::ChatResult& result);
    void failed(const QString& error);

protected:
    friend class ChatProvider;
    // Subclasses send the request here, once a slot is free.
    virtual void startRequest() = 0;
    virtual void abortRequest() = 0;

    void finishWith(const ChatResult& result);
    void failWith(const QString& error);

private:
    bool m_queued = false;
    bool m_done = false;
    bool m_started = false;
};

// A model service an agent talks to. Requests beyond the provider's
// concurrency limit wait in a queue (PolyStrata answers one at a time).
class ChatProvider : public QObject {
    Q_OBJECT
public:
    explicit ChatProvider(const ProviderConfig& config, QObject* parent = nullptr);

    const ProviderConfig& config() const { return m_config; }
    void setConfig(const ProviderConfig& config);

    // Starts (or queues) a request. The provider owns the call.
    ChatCall* chat(const ChatRequest& request);

    int runningCount() const { return m_running; }
    int queuedCount() const { return static_cast<int>(m_waiting.size()); }

    // Models the server offers (empty list plus error on failure).
    using ModelsCallback = std::function<void(const QStringList& models, const QString& error)>;
    virtual void listModels(ModelsCallback done) = 0;

protected:
    virtual ChatCall* createCall(const ChatRequest& request) = 0;

private:
    void pump();
    void onCallEnded(ChatCall* call);

    ProviderConfig m_config;
    int m_running = 0;
    QQueue<QPointer<ChatCall>> m_waiting;
};

} // namespace thunderhead::core

Q_DECLARE_METATYPE(thunderhead::core::ChatResult)
