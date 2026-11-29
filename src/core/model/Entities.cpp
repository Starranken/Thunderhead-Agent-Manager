#include "core/model/Entities.h"

#include <QUuid>

#include <array>
#include <utility>

namespace thunderhead::core {

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool isValidId(const QString& id)
{
    if (id.isEmpty() || id.size() > 64)
        return false;
    for (const QChar c : id) {
        const bool ok = (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
            || (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
            || (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('_')
            || c == QLatin1Char('-');
        if (!ok)
            return false;
    }
    return true;
}

const QStringList& PermissionProfile::knownGitActions()
{
    // "push" is listed so it can be named in a profile, but the enforcer (M3)
    // always routes remote writes through an approval regardless.
    static const QStringList actions = {
        QStringLiteral("status"),
        QStringLiteral("diff"),
        QStringLiteral("log"),
        QStringLiteral("add"),
        QStringLiteral("commit"),
        QStringLiteral("branch"),
        QStringLiteral("checkout"),
        QStringLiteral("push"),
    };
    return actions;
}

namespace {

template <typename Enum, std::size_t N>
using NameTable = std::array<std::pair<Enum, const char*>, N>;

constexpr NameTable<RoomKind, 2> kRoomKinds { {
    { RoomKind::Thunderhead, "thunderhead" },
    { RoomKind::Project, "project" },
} };

constexpr NameTable<LocationKind, 3> kLocationKinds { {
    { LocationKind::Local, "local" },
    { LocationKind::GitHub, "github" },
    { LocationKind::Cloud, "cloud" },
} };

constexpr NameTable<TaskStatus, 6> kTaskStatuses { {
    { TaskStatus::Backlog, "backlog" },
    { TaskStatus::Todo, "todo" },
    { TaskStatus::InProgress, "in_progress" },
    { TaskStatus::Review, "review" },
    { TaskStatus::Done, "done" },
    { TaskStatus::Blocked, "blocked" },
} };

template <typename Enum, std::size_t N>
QString lookupName(const NameTable<Enum, N>& table, Enum value)
{
    for (const auto& [e, name] : table) {
        if (e == value)
            return QString::fromLatin1(name);
    }
    Q_ASSERT_X(false, "lookupName", "enum value missing from name table");
    return {};
}

template <typename Enum, std::size_t N>
bool lookupValue(const NameTable<Enum, N>& table, const QString& name, Enum* out)
{
    for (const auto& [e, n] : table) {
        if (name == QLatin1String(n)) {
            *out = e;
            return true;
        }
    }
    return false;
}

} // namespace

QString nameOf(RoomKind kind)
{
    return lookupName(kRoomKinds, kind);
}
QString nameOf(LocationKind kind)
{
    return lookupName(kLocationKinds, kind);
}
QString nameOf(TaskStatus status)
{
    return lookupName(kTaskStatuses, status);
}

bool fromName(const QString& name, RoomKind* out)
{
    return lookupValue(kRoomKinds, name, out);
}
bool fromName(const QString& name, LocationKind* out)
{
    return lookupValue(kLocationKinds, name, out);
}
bool fromName(const QString& name, TaskStatus* out)
{
    return lookupValue(kTaskStatuses, name, out);
}

} // namespace thunderhead::core
