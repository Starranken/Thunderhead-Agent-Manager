#include "core/providers/ChatProvider.h"

namespace thunderhead::core {

// ------------------------------------------------------------------ ChatCall

void ChatCall::cancel()
{
    if (m_done)
        return;
    if (m_started)
        abortRequest();
    failWith(tr("cancelled"));
}

void ChatCall::finishWith(const ChatResult& result)
{
    if (m_done)
        return;
    m_done = true;
    emit finished(result);
    deleteLater();
}

void ChatCall::failWith(const QString& error)
{
    if (m_done)
        return;
    m_done = true;
    emit failed(error);
    deleteLater();
}

// ------------------------------------------------------------------ ChatProvider

ChatProvider::ChatProvider(const ProviderConfig& config, QObject* parent)
    : QObject(parent)
    , m_config(config)
{
}

void ChatProvider::setConfig(const ProviderConfig& config)
{
    m_config = config;
    pump(); // a higher limit may free slots
}

ChatCall* ChatProvider::chat(const ChatRequest& request)
{
    ChatCall* call = createCall(request);
    call->setParent(this);
    // Either way it ends, its slot (or queue place) is released.
    connect(call, &ChatCall::finished, this, [this, call] { onCallEnded(call); });
    connect(call, &ChatCall::failed, this, [this, call] { onCallEnded(call); });
    m_waiting.enqueue(call);
    if (m_running >= qMax(1, m_config.maxConcurrent)) {
        call->m_queued = true;
        emit call->queued();
    }
    pump();
    return call;
}

void ChatProvider::pump()
{
    while (m_running < qMax(1, m_config.maxConcurrent) && !m_waiting.isEmpty()) {
        QPointer<ChatCall> call = m_waiting.dequeue();
        if (!call || call->m_done)
            continue; // cancelled while waiting
        ++m_running;
        call->m_queued = false;
        call->m_started = true;
        emit call->started();
        call->startRequest();
    }
}

void ChatProvider::onCallEnded(ChatCall* call)
{
    if (call->m_started) {
        call->m_started = false;
        --m_running;
    } else {
        m_waiting.removeAll(call);
    }
    pump();
}

} // namespace thunderhead::core
