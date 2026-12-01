#include "core/thunderhead/ChatLog.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace thunderhead::core {

namespace {

struct KindName {
    ChatEntry::Kind kind;
    const char* name;
};

constexpr KindName kKindNames[] = {
    { ChatEntry::Kind::User, "user" },
    { ChatEntry::Kind::Thunderhead, "thunderhead" },
    { ChatEntry::Kind::Tool, "tool" },
    { ChatEntry::Kind::Event, "event" },
    { ChatEntry::Kind::Notice, "notice" },
    { ChatEntry::Kind::Error, "error" },
    { ChatEntry::Kind::Approval, "approval" },
};

} // namespace

QString nameOf(ChatEntry::Kind kind)
{
    for (const KindName& k : kKindNames) {
        if (k.kind == kind)
            return QString::fromLatin1(k.name);
    }
    return {};
}

bool fromName(const QString& name, ChatEntry::Kind* out)
{
    for (const KindName& k : kKindNames) {
        if (name == QLatin1String(k.name)) {
            *out = k.kind;
            return true;
        }
    }
    return false;
}

ChatLog::ChatLog(QObject* parent)
    : QObject(parent)
{
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(1000);
    connect(&m_saveTimer, &QTimer::timeout, this, [this] { save(); });
}

ChatLog::~ChatLog()
{
    if (m_saveTimer.isActive())
        save();
}

void ChatLog::append(ChatEntry::Kind kind, const QString& text, const QString& approvalId)
{
    ChatEntry entry;
    entry.kind = kind;
    entry.text = text.left(kMaxEntryChars);
    entry.at = QDateTime::currentDateTimeUtc();
    entry.approvalId = approvalId;
    m_entries << entry;
    while (m_entries.size() > kCap)
        m_entries.removeFirst();
    emit appended(entry);
    scheduleSave();
}

void ChatLog::clear()
{
    m_entries.clear();
    emit cleared();
    scheduleSave();
}

void ChatLog::setFile(const QString& path)
{
    m_saveTimer.stop();
    m_file = path;
    m_entries.clear();
    QFile file(path);
    if (!path.isEmpty() && file.open(QIODevice::ReadOnly)) {
        const QJsonArray items = QJsonDocument::fromJson(file.readAll())
                                     .object()
                                     .value(QStringLiteral("entries"))
                                     .toArray();
        for (const QJsonValue& v : items) {
            const QJsonObject o = v.toObject();
            ChatEntry entry;
            if (!fromName(o.value(QStringLiteral("kind")).toString(), &entry.kind))
                continue;
            entry.text = o.value(QStringLiteral("text")).toString().left(kMaxEntryChars);
            entry.at = QDateTime::fromString(
                o.value(QStringLiteral("at")).toString(), Qt::ISODateWithMs);
            entry.approvalId = o.value(QStringLiteral("approval")).toString();
            m_entries << entry;
        }
        while (m_entries.size() > kCap)
            m_entries.removeFirst();
    }
    emit cleared(); // listeners rebuild from entries()
}

bool ChatLog::save(QString* error) const
{
    if (m_file.isEmpty())
        return true;
    QJsonArray items;
    for (const ChatEntry& e : m_entries) {
        QJsonObject o { { QStringLiteral("kind"), nameOf(e.kind) },
            { QStringLiteral("text"), e.text },
            { QStringLiteral("at"), e.at.toString(Qt::ISODateWithMs) } };
        if (!e.approvalId.isEmpty())
            o.insert(QStringLiteral("approval"), e.approvalId);
        items.append(o);
    }
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile file(m_file);
    const QByteArray data = QJsonDocument(
        QJsonObject { { QStringLiteral("formatVersion"), 1 },
            { QStringLiteral("entries"),
                items } }).toJson(QJsonDocument::Indented);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

void ChatLog::scheduleSave()
{
    if (!m_file.isEmpty())
        m_saveTimer.start();
}

} // namespace thunderhead::core
