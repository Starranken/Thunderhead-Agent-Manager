#include "core/persistence/WorkspaceStore.h"

#include "core/AppInfo.h"
#include "core/memory/ProjectMemory.h"
#include "core/model/Workspace.h"
#include "core/persistence/JsonCodec.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

namespace thunderhead::core {

namespace {

QString tr(const char* text)
{
    return QCoreApplication::translate("WorkspaceStore", text);
}

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

bool writeAtomically(const QString& path, const QByteArray& data, QString* error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return fail(error,
            tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    if (file.write(data) != data.size() || !file.commit())
        return fail(error,
            tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    return true;
}

bool readJsonObject(const QString& path, QJsonObject* out, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(error,
            tr("Cannot read %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(error,
            tr("%1 is not valid JSON (at byte %2: %3).")
                .arg(QDir::toNativeSeparators(path))
                .arg(parseError.offset)
                .arg(parseError.errorString()));
    }
    if (!doc.isObject())
        return fail(
            error, tr("%1 does not contain a JSON object.").arg(QDir::toNativeSeparators(path)));
    *out = doc.object();
    return true;
}

// Checks the format marker and version shared by every file we write.
bool checkHeader(const QJsonObject& obj, const QString& path, QString* error)
{
    const int version = obj.value(QStringLiteral("formatVersion")).toInt(-1);
    if (version < 1)
        return fail(
            error, tr("%1 has no valid format version.").arg(QDir::toNativeSeparators(path)));
    if (version > WorkspaceStore::kFormatVersion) {
        return fail(error,
            tr("%1 was saved by a newer version of Thunderhead (format %2; this version reads up "
               "to %3). Update the app to open it.")
                .arg(QDir::toNativeSeparators(path))
                .arg(version)
                .arg(WorkspaceStore::kFormatVersion));
    }
    return true;
}

template <typename T>
bool readArray(const QJsonObject& obj, const char* key, QList<T>* out, QStringList* errors)
{
    const QJsonValue value = obj.value(QLatin1String(key));
    if (value.isUndefined() || value.isNull())
        return true; // an absent list is an empty list
    if (!value.isArray()) {
        *errors << tr("\"%1\" must be a list.").arg(QLatin1String(key));
        return false;
    }
    const QJsonArray array = value.toArray();
    bool ok = true;
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString where = QStringLiteral("%1[%2]").arg(QLatin1String(key)).arg(i);
        if (!array.at(i).isObject()) {
            *errors << tr("%1 must be an object.").arg(where);
            ok = false;
            continue;
        }
        T item;
        if (json::fromJson(array.at(i).toObject(), where, &item, errors))
            out->append(item);
        else
            ok = false;
    }
    return ok;
}

template <typename T> QJsonArray writeArray(const QList<T>& list)
{
    QJsonArray array;
    for (const T& item : list)
        array.append(json::toJson(item));
    return array;
}

QString describeProblems(const QString& path, const QStringList& problems)
{
    constexpr qsizetype kShown = 10;
    QStringList shown = problems.mid(0, kShown);
    if (problems.size() > kShown)
        shown << tr("…and %1 more.").arg(problems.size() - kShown);
    return tr("%1 has problems:\n%2")
        .arg(QDir::toNativeSeparators(path), shown.join(QLatin1Char('\n')));
}

} // namespace

// ------------------------------------------------------------------ Paths

QString WorkspaceStore::workspaceFile(const QString& dir)
{
    return QDir(dir).filePath(QStringLiteral("workspace.json"));
}

QString WorkspaceStore::projectDir(const QString& dir, const QString& roomId)
{
    Q_ASSERT(isValidId(roomId));
    return QDir(dir).filePath(QStringLiteral("projects/") + roomId);
}

QString WorkspaceStore::boardFile(const QString& dir, const QString& roomId)
{
    return QDir(projectDir(dir, roomId)).filePath(QStringLiteral("board.json"));
}

QString WorkspaceStore::memoryFile(const QString& dir, const QString& roomId)
{
    return QDir(projectDir(dir, roomId)).filePath(QStringLiteral("memory.md"));
}

bool WorkspaceStore::isWorkspaceDir(const QString& dir)
{
    return QFileInfo(workspaceFile(dir)).isFile();
}

QString WorkspaceStore::workspacesRoot()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("workspaces"));
}

QString WorkspaceStore::defaultDirFor(const QString& workspaceName)
{
    // Keep letters, digits, spaces, '-' and '_'; this is safe on every OS.
    static const QRegularExpression unsafe(QStringLiteral("[^\\p{L}\\p{N} _-]+"));
    QString folder = workspaceName;
    folder.replace(unsafe, QStringLiteral("-"));
    folder = folder.trimmed();
    while (folder.endsWith(QLatin1Char('.')))
        folder.chop(1);
    if (folder.isEmpty())
        folder = QStringLiteral("workspace");
    folder = folder.left(80).trimmed();

    // Windows reserves these device names, with or without an extension.
    static const QRegularExpression reserved(
        QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])$"),
        QRegularExpression::CaseInsensitiveOption);
    if (reserved.match(folder).hasMatch())
        folder += QLatin1Char('_');
    return QDir(workspacesRoot()).filePath(folder);
}

// ------------------------------------------------------------------ Save

bool WorkspaceStore::save(const Workspace& workspace, const QString& dir, QString* error)
{
    if (!QDir().mkpath(dir))
        return fail(error, tr("Cannot create folder %1.").arg(QDir::toNativeSeparators(dir)));

    // Boards and memory first; workspace.json last as the commit point.
    for (const Room& room : workspace.rooms()) {
        if (room.kind != RoomKind::Project)
            continue;
        const QString folder = projectDir(dir, room.id);
        if (!QDir().mkpath(folder))
            return fail(
                error, tr("Cannot create folder %1.").arg(QDir::toNativeSeparators(folder)));

        const QJsonObject board {
            { QStringLiteral("formatVersion"), kFormatVersion },
            { QStringLiteral("roomId"), room.id },
            { QStringLiteral("tasks"), writeArray(workspace.tasksInRoom(room.id)) },
        };
        if (!writeAtomically(boardFile(dir, room.id), QJsonDocument(board).toJson(), error))
            return false;

        // Memory is owned by its writers (the Thunderhead, later); only create it.
        if (!QFileInfo::exists(memoryFile(dir, room.id))
            && !writeMemory(dir, room.id, ProjectMemory::initialText(room), error))
            return false;
    }

    const QJsonObject root {
        { QStringLiteral("format"), QLatin1String(kFormatName) },
        { QStringLiteral("formatVersion"), kFormatVersion },
        { QStringLiteral("appVersion"), AppInfo::versionString() },
        { QStringLiteral("name"), workspace.name() },
        { QStringLiteral("rooms"), writeArray(workspace.rooms()) },
        { QStringLiteral("hallways"), writeArray(workspace.hallways()) },
        { QStringLiteral("roles"), writeArray(workspace.roles()) },
        { QStringLiteral("agents"), writeArray(workspace.agents()) },
    };
    return writeAtomically(workspaceFile(dir), QJsonDocument(root).toJson(), error);
}

// ------------------------------------------------------------------ Load

WorkspaceStore::LoadResult WorkspaceStore::load(const QString& dir)
{
    LoadResult result;
    const QString path = workspaceFile(dir);

    QJsonObject root;
    if (!readJsonObject(path, &root, &result.error) || !checkHeader(root, path, &result.error))
        return result;
    if (root.value(QStringLiteral("format")).toString() != QLatin1String(kFormatName)) {
        result.error
            = tr("%1 is not a Thunderhead workspace file.").arg(QDir::toNativeSeparators(path));
        return result;
    }

    auto workspace = std::make_unique<Workspace>(root.value(QStringLiteral("name")).toString());
    QStringList problems;
    QList<Room> rooms;
    readArray(root, "rooms", &rooms, &problems);
    readArray(root, "hallways", &workspace->m_hallways, &problems);
    readArray(root, "roles", &workspace->m_roles, &problems);
    readArray(root, "agents", &workspace->m_agents, &problems);
    workspace->m_rooms = rooms; // replaces the default Thunderhead room
    if (!problems.isEmpty()) {
        result.error = describeProblems(path, problems);
        return result;
    }
    if (workspace->name().trimmed().isEmpty())
        workspace->m_name = QFileInfo(dir).fileName();

    // Boards: one per project room. A missing board is an empty board.
    for (const Room& room : std::as_const(rooms)) {
        if (room.kind != RoomKind::Project || !isValidId(room.id))
            continue; // invalid ids are reported by validate() below
        const QString boardPath = boardFile(dir, room.id);
        if (!QFileInfo::exists(boardPath))
            continue;

        QJsonObject board;
        if (!readJsonObject(boardPath, &board, &result.error)
            || !checkHeader(board, boardPath, &result.error))
            return result;
        if (board.value(QStringLiteral("roomId")).toString() != room.id) {
            result.error
                = tr("%1 belongs to a different room.").arg(QDir::toNativeSeparators(boardPath));
            return result;
        }
        QList<Task> tasks;
        if (!readArray(board, "tasks", &tasks, &problems)) {
            result.error = describeProblems(boardPath, problems);
            return result;
        }
        for (Task& task : tasks) {
            task.roomId = room.id;
            workspace->m_tasks.append(task);
        }
    }

    if (const QStringList invalid = workspace->validate(); !invalid.isEmpty()) {
        result.error = describeProblems(path, invalid);
        return result;
    }
    result.workspace = std::move(workspace);
    return result;
}

// ------------------------------------------------------------------ Memory

QString WorkspaceStore::readMemory(const QString& dir, const QString& roomId, QString* error)
{
    if (error)
        error->clear();
    QFile file(memoryFile(dir, roomId));
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        fail(error,
            tr("Cannot read %1: %2")
                .arg(QDir::toNativeSeparators(file.fileName()), file.errorString()));
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

bool WorkspaceStore::writeMemory(
    const QString& dir, const QString& roomId, const QString& text, QString* error)
{
    if (!QDir().mkpath(projectDir(dir, roomId)))
        return fail(error, tr("Cannot create the project folder for %1.").arg(roomId));
    return writeAtomically(memoryFile(dir, roomId), text.toUtf8(), error);
}

} // namespace thunderhead::core
