#pragma once

#include "core/thunderhead/ChatLog.h"

#include <QPointer>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace thunderhead::core {
class ApprovalQueue;
class Thunderhead;
class Workspace;
} // namespace thunderhead::core

namespace thunderhead::gui {

// The chat with the Thunderhead: your messages, its answers, its tool calls
// and the events it was told about, with its approval requests as inline
// cards. Enter sends; Shift+Enter starts a new line.
class ThunderheadChat : public QWidget {
    Q_OBJECT
public:
    explicit ThunderheadChat(QWidget* parent = nullptr);
    ~ThunderheadChat() override;

    void setSources(
        core::Thunderhead* thunderhead, core::ApprovalQueue* approvals, core::Workspace* workspace);

    // Sends what is in the input box.
    void send();
    // Asks first when `confirm` is true.
    void newConversation(bool confirm = true);

    QPlainTextEdit* input() const { return m_input; }
    int entryCount() const;
    QString statusText() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild();
    void addEntry(const core::ChatEntry& entry);
    QWidget* makeEntry(const core::ChatEntry& entry);
    void updateStatus();
    void scrollToEnd();
    QString agentName(const QString& agentId) const;

    QPointer<core::Thunderhead> m_thunderhead;
    QPointer<core::ApprovalQueue> m_approvals;
    QPointer<core::Workspace> m_workspace;
    QList<QMetaObject::Connection> m_connections;

    QLabel* m_status = nullptr;
    QPushButton* m_stop = nullptr;
    QPushButton* m_new = nullptr;
    QScrollArea* m_scroll = nullptr;
    QWidget* m_entries = nullptr;
    QVBoxLayout* m_entryLayout = nullptr;
    QLabel* m_hint = nullptr;
    QPlainTextEdit* m_input = nullptr;
    QPushButton* m_send = nullptr;
};

} // namespace thunderhead::gui
