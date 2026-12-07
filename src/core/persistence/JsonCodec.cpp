#include "core/persistence/JsonCodec.h"

#include <QJsonArray>
#include <QJsonValue>

#include <limits>
#include <utility>

namespace thunderhead::core::json {

namespace {

QJsonArray toArray(const QStringList& list)
{
    return QJsonArray::fromStringList(list);
}

QString timestamp(const QDateTime& when)
{
    return when.isValid() ? when.toUTC().toString(Qt::ISODateWithMs) : QString();
}

// Reads fields from one JSON object, collecting a message for each problem.
class Reader {
public:
    Reader(const QJsonObject& obj, QString where, QStringList* errors)
        : m_obj(obj)
        , m_where(std::move(where))
        , m_errors(errors)
    {
    }

    bool ok() const { return m_ok; }

    QString string(const char* key, bool required = false)
    {
        const QJsonValue v = m_obj.value(QLatin1String(key));
        if (v.isUndefined() || v.isNull()) {
            if (required)
                problem(key, QStringLiteral("is missing"));
            return {};
        }
        if (!v.isString()) {
            problem(key, QStringLiteral("must be text"));
            return {};
        }
        return v.toString();
    }

    QStringList stringList(const char* key)
    {
        const QJsonValue v = m_obj.value(QLatin1String(key));
        if (v.isUndefined() || v.isNull())
            return {};
        if (!v.isArray()) {
            problem(key, QStringLiteral("must be a list"));
            return {};
        }
        QStringList result;
        for (const QJsonValue& item : v.toArray()) {
            if (!item.isString()) {
                problem(key, QStringLiteral("must contain only text"));
                return {};
            }
            result << item.toString();
        }
        return result;
    }

    bool boolean(const char* key, bool fallback)
    {
        const QJsonValue v = m_obj.value(QLatin1String(key));
        if (v.isUndefined() || v.isNull())
            return fallback;
        if (!v.isBool()) {
            problem(key, QStringLiteral("must be true or false"));
            return fallback;
        }
        return v.toBool();
    }

    double number(const char* key, double fallback)
    {
        const QJsonValue v = m_obj.value(QLatin1String(key));
        if (v.isUndefined() || v.isNull())
            return fallback;
        if (!v.isDouble()) {
            problem(key, QStringLiteral("must be a number"));
            return fallback;
        }
        return v.toDouble();
    }

    int integer(const char* key, int fallback)
    {
        const double d = number(key, fallback);
        constexpr double lo = std::numeric_limits<int>::min();
        constexpr double hi = std::numeric_limits<int>::max();
        if (!(d >= lo && d <= hi) || static_cast<double>(static_cast<int>(d)) != d) {
            problem(key, QStringLiteral("must be a whole number"));
            return fallback;
        }
        return static_cast<int>(d);
    }

    QJsonObject object(const char* key)
    {
        const QJsonValue v = m_obj.value(QLatin1String(key));
        if (v.isUndefined() || v.isNull())
            return {};
        if (!v.isObject()) {
            problem(key, QStringLiteral("must be an object"));
            return {};
        }
        return v.toObject();
    }

    template <typename Enum> Enum enumValue(const char* key, Enum fallback, bool required = false)
    {
        const QString name = string(key, required);
        if (name.isEmpty())
            return fallback;
        Enum value = fallback;
        if (!fromName(name, &value))
            problem(key, QStringLiteral("has an unknown value \"%1\"").arg(name));
        return value;
    }

    QDateTime dateTime(const char* key)
    {
        const QString text = string(key);
        if (text.isEmpty())
            return {};
        QDateTime when = QDateTime::fromString(text, Qt::ISODateWithMs);
        if (!when.isValid()) {
            problem(key, QStringLiteral("is not a valid date and time"));
            return {};
        }
        return when.toUTC();
    }

    QString nested(const char* key) const
    {
        return m_where + QLatin1Char('.') + QLatin1String(key);
    }

private:
    void problem(const char* key, const QString& what)
    {
        m_ok = false;
        if (m_errors)
            *m_errors << QStringLiteral("%1.%2 %3.").arg(m_where, QLatin1String(key), what);
    }

    QJsonObject m_obj;
    QString m_where;
    QStringList* m_errors;
    bool m_ok = true;
};

} // namespace

// ------------------------------------------------------------------ Writers

QJsonObject toJson(const Room& r)
{
    return {
        { QStringLiteral("id"), r.id },
        { QStringLiteral("name"), r.name },
        { QStringLiteral("kind"), nameOf(r.kind) },
        { QStringLiteral("description"), r.description },
        { QStringLiteral("location"),
            QJsonObject {
                { QStringLiteral("kind"), nameOf(r.location.kind) },
                { QStringLiteral("path"), r.location.path },
            } },
        { QStringLiteral("position"),
            QJsonObject {
                { QStringLiteral("x"), r.position.x() },
                { QStringLiteral("y"), r.position.y() },
            } },
    };
}

QJsonObject toJson(const Hallway& h)
{
    return {
        { QStringLiteral("id"), h.id },
        { QStringLiteral("roomA"), h.roomA },
        { QStringLiteral("roomB"), h.roomB },
        { QStringLiteral("open"), h.open },
    };
}

QJsonObject toJson(const Role& r)
{
    return {
        { QStringLiteral("id"), r.id },
        { QStringLiteral("name"), r.name },
        { QStringLiteral("systemPrompt"), r.systemPrompt },
        { QStringLiteral("defaultTools"), toArray(r.defaultTools) },
    };
}

QJsonObject toJson(const Agent& a)
{
    const PermissionProfile& p = a.permissions;
    return {
        { QStringLiteral("id"), a.id },
        { QStringLiteral("name"), a.name },
        { QStringLiteral("roleId"), a.roleId },
        { QStringLiteral("provider"),
            QJsonObject {
                { QStringLiteral("id"), a.provider.providerId },
                { QStringLiteral("model"), a.provider.model },
            } },
        { QStringLiteral("roomId"), a.roomId },
        { QStringLiteral("permissions"),
            QJsonObject {
                { QStringLiteral("allowedPaths"), toArray(p.allowedPaths) },
                { QStringLiteral("allowedCommands"), toArray(p.allowedCommands) },
                { QStringLiteral("allowedHosts"), toArray(p.allowedHosts) },
                { QStringLiteral("gitActions"), toArray(p.gitActions) },
                { QStringLiteral("spendLimitUsd"), p.spendLimitUsd },
            } },
        { QStringLiteral("skillTags"), toArray(a.skillTags) },
    };
}

QJsonObject toJson(const Task& t)
{
    QJsonObject o {
        { QStringLiteral("id"), t.id },
        { QStringLiteral("title"), t.title },
        { QStringLiteral("description"), t.description },
        { QStringLiteral("assigneeId"), t.assigneeId },
        { QStringLiteral("status"), nameOf(t.status) },
        { QStringLiteral("resultSummary"), t.resultSummary },
        { QStringLiteral("createdAt"), timestamp(t.createdAt) },
        { QStringLiteral("updatedAt"), timestamp(t.updatedAt) },
    };
    if (!t.dependsOn.isEmpty())
        o.insert(QStringLiteral("dependsOn"), toArray(t.dependsOn));
    if (t.startWhenReady)
        o.insert(QStringLiteral("startWhenReady"), true);
    return o;
}

// ------------------------------------------------------------------ Readers

bool fromJson(const QJsonObject& obj, const QString& where, Room* out, QStringList* errors)
{
    Reader in(obj, where, errors);
    Room r;
    r.id = in.string("id", true);
    r.name = in.string("name", true);
    r.kind = in.enumValue("kind", RoomKind::Project, true);
    r.description = in.string("description");

    Reader location(in.object("location"), in.nested("location"), errors);
    r.location.kind = location.enumValue("kind", LocationKind::Local);
    r.location.path = location.string("path");

    Reader position(in.object("position"), in.nested("position"), errors);
    r.position = QPoint(position.integer("x", 0), position.integer("y", 0));

    if (!in.ok() || !location.ok() || !position.ok())
        return false;
    *out = r;
    return true;
}

bool fromJson(const QJsonObject& obj, const QString& where, Hallway* out, QStringList* errors)
{
    Reader in(obj, where, errors);
    Hallway h;
    h.id = in.string("id", true);
    h.roomA = in.string("roomA", true);
    h.roomB = in.string("roomB", true);
    h.open = in.boolean("open", true);
    if (!in.ok())
        return false;
    *out = h;
    return true;
}

bool fromJson(const QJsonObject& obj, const QString& where, Role* out, QStringList* errors)
{
    Reader in(obj, where, errors);
    Role r;
    r.id = in.string("id", true);
    r.name = in.string("name", true);
    r.systemPrompt = in.string("systemPrompt");
    r.defaultTools = in.stringList("defaultTools");
    if (!in.ok())
        return false;
    *out = r;
    return true;
}

bool fromJson(const QJsonObject& obj, const QString& where, Agent* out, QStringList* errors)
{
    Reader in(obj, where, errors);
    Agent a;
    a.id = in.string("id", true);
    a.name = in.string("name", true);
    a.roleId = in.string("roleId", true);
    a.roomId = in.string("roomId", true);
    a.skillTags = in.stringList("skillTags");

    Reader provider(in.object("provider"), in.nested("provider"), errors);
    a.provider.providerId = provider.string("id");
    a.provider.model = provider.string("model");

    Reader perms(in.object("permissions"), in.nested("permissions"), errors);
    a.permissions.allowedPaths = perms.stringList("allowedPaths");
    a.permissions.allowedCommands = perms.stringList("allowedCommands");
    a.permissions.allowedHosts = perms.stringList("allowedHosts");
    a.permissions.gitActions = perms.stringList("gitActions");
    a.permissions.spendLimitUsd = perms.number("spendLimitUsd", 0.0);

    if (!in.ok() || !provider.ok() || !perms.ok())
        return false;
    *out = a;
    return true;
}

bool fromJson(const QJsonObject& obj, const QString& where, Task* out, QStringList* errors)
{
    Reader in(obj, where, errors);
    Task t;
    t.id = in.string("id", true);
    t.title = in.string("title", true);
    t.description = in.string("description");
    t.assigneeId = in.string("assigneeId");
    t.status = in.enumValue("status", TaskStatus::Backlog, true);
    t.resultSummary = in.string("resultSummary");
    t.dependsOn = in.stringList("dependsOn");
    t.startWhenReady = obj.value(QStringLiteral("startWhenReady")).toBool(false);
    t.createdAt = in.dateTime("createdAt");
    t.updatedAt = in.dateTime("updatedAt");
    if (!in.ok())
        return false;
    *out = t;
    return true;
}

} // namespace thunderhead::core::json
