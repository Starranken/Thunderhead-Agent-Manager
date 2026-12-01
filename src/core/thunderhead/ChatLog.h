#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QTimer>

namespace thunderhead::core {

struct ChatEntry {
    enum class Kind {
        User, // what you wrote
        Thunderhead, // what it answered
        Tool, // one of its tool calls, briefly
        Event, // something that happened (a task finished, a message arrived)
        Notice, // the app speaking (started, stopped, report_to_user)
        Error,
        Approval, // an approval request it raised (shown as a card)
    };

    Kind kind = Kind::Notice;
    QString text;
    QDateTime at; // UTC
    QString approvalId; // Approval entries

    bool operator==(const ChatEntry&) const = default;
};

QString nameOf(ChatEntry::Kind kind);
bool fromName(const QString& name, ChatEntry::Kind* out);

// The conversation with the Thunderhead as shown in the chat panel: capped,
// and saved in the workspace so it is still there after a restart. (The
// Thunderhead's own memory of the conversation is Claude Code's session.)
class ChatLog : public QObject {
    Q_OBJECT
public:
    static constexpr int kCap = 300;
    static constexpr int kMaxEntryChars = 20000;

    explicit ChatLog(QObject* parent = nullptr);
    ~ChatLog() override;

    const QList<ChatEntry>& entries() const { return m_entries; }
    void append(ChatEntry::Kind kind, const QString& text, const QString& approvalId = {});
    void clear();

    // Saving: after a change, a moment later (and when destroyed).
    void setFile(const QString& path); // loads it; empty = not saved
    bool save(QString* error = nullptr) const;

signals:
    void appended(const thunderhead::core::ChatEntry& entry);
    void cleared();

private:
    void scheduleSave();

    QList<ChatEntry> m_entries;
    QString m_file;
    QTimer m_saveTimer;
};

} // namespace thunderhead::core
