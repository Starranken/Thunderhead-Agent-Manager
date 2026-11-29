#include "core/memory/ProjectMemory.h"
#include "core/model/ExampleWorkspace.h"
#include "core/model/Workspace.h"
#include "core/persistence/WorkspaceStore.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace thunderhead::core;

namespace {

QJsonObject readJson(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool writeJson(const QString& path, const QJsonObject& obj)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(obj).toJson()) > 0;
}

bool writeText(const QString& path, const QByteArray& text)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
}

// Compares every collection, so a round trip that drops or alters any field fails.
void compareWorkspaces(const Workspace& a, const Workspace& b)
{
    QCOMPARE(a.name(), b.name());
    QCOMPARE(a.rooms(), b.rooms());
    QCOMPARE(a.hallways(), b.hallways());
    QCOMPARE(a.roles(), b.roles());
    QCOMPARE(a.agents(), b.agents());

    // Tasks are stored per board, so compare them by id rather than by order.
    QCOMPARE(a.tasks().size(), b.tasks().size());
    for (const Task& t : a.tasks()) {
        const Task* other = b.task(t.id);
        QVERIFY2(other, qPrintable(t.id));
        QCOMPARE(*other, t);
    }
}

} // namespace

class TestWorkspaceStore : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void roundTripExampleWorkspace()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto original = createExampleWorkspace(QStringLiteral("Round Trip"));

        // Exercise fields the example leaves at defaults.
        Agent ada = *original->agent(QStringLiteral("example-ada"));
        ada.permissions.allowedPaths = { QStringLiteral("C:/Projects/script") };
        ada.permissions.allowedCommands = { QStringLiteral("python"), QStringLiteral("pytest") };
        ada.permissions.allowedHosts = { QStringLiteral("pypi.org") };
        ada.permissions.spendLimitUsd = 2.5;
        QVERIFY(original->updateAgent(ada));
        Room script = *original->room(QStringLiteral("example-python-script"));
        script.location = { LocationKind::Local, QStringLiteral("/home/me/script") };
        script.position = QPoint(-7, 42);
        QVERIFY(original->updateRoom(script));
        Hallway closed = original->hallways().first();
        closed.open = false;
        QVERIFY(original->updateHallway(closed));
        Task done = *original->task(QStringLiteral("example-task-plan"));
        done.resultSummary = QStringLiteral("Reads a CSV, prints totals. Ünïcödé ✓");
        QVERIFY(original->updateTask(done));

        QString error;
        QVERIFY2(WorkspaceStore::save(*original, dir.path(), &error), qPrintable(error));

        const auto loaded = WorkspaceStore::load(dir.path());
        QVERIFY2(loaded.ok(), qPrintable(loaded.error));
        compareWorkspaces(*original, *loaded.workspace);
    }

    void savingTwiceGivesIdenticalFiles()
    {
        QTemporaryDir dir;
        auto ws = createExampleWorkspace(QStringLiteral("Stable"));
        QVERIFY(WorkspaceStore::save(*ws, dir.path()));
        const QJsonObject first = readJson(WorkspaceStore::workspaceFile(dir.path()));

        const auto loaded = WorkspaceStore::load(dir.path());
        QVERIFY(loaded.ok());
        QVERIFY(WorkspaceStore::save(*loaded.workspace, dir.path()));
        QCOMPARE(readJson(WorkspaceStore::workspaceFile(dir.path())), first);
    }

    void createsExpectedFiles()
    {
        QTemporaryDir dir;
        auto ws = createExampleWorkspace(QStringLiteral("Files"));
        QVERIFY(WorkspaceStore::save(*ws, dir.path()));

        QVERIFY(WorkspaceStore::isWorkspaceDir(dir.path()));
        for (const Room& room : ws->rooms()) {
            const bool isProject = room.kind == RoomKind::Project;
            QCOMPARE(QFile::exists(WorkspaceStore::boardFile(dir.path(), room.id)), isProject);
            QCOMPARE(QFile::exists(WorkspaceStore::memoryFile(dir.path(), room.id)), isProject);
        }

        const QJsonObject root = readJson(WorkspaceStore::workspaceFile(dir.path()));
        QCOMPARE(root.value(QStringLiteral("format")).toString(),
            QString::fromLatin1(WorkspaceStore::kFormatName));
        QCOMPARE(
            root.value(QStringLiteral("formatVersion")).toInt(), WorkspaceStore::kFormatVersion);

        const QJsonObject board = readJson(
            WorkspaceStore::boardFile(dir.path(), QStringLiteral("example-python-script")));
        QCOMPARE(board.value(QStringLiteral("tasks")).toArray().size(), 4);
    }

    void memoryIsCreatedOnceAndNeverOverwritten()
    {
        QTemporaryDir dir;
        auto ws = createExampleWorkspace(QStringLiteral("Memory"));
        const QString room = QStringLiteral("example-python-script");
        QVERIFY(WorkspaceStore::save(*ws, dir.path()));

        const QString initial = WorkspaceStore::readMemory(dir.path(), room);
        QVERIFY(initial.startsWith(QStringLiteral("# Python Script")));
        QVERIFY(ProjectMemory::section(initial, QString::fromLatin1(ProjectMemory::kGoal))
                    .contains(QStringLiteral("Python")));

        const QString edited = initial + QStringLiteral("\nEdited by the Thunderhead.\n");
        QVERIFY(WorkspaceStore::writeMemory(dir.path(), room, edited));
        QVERIFY(WorkspaceStore::save(*ws, dir.path()));
        QCOMPARE(WorkspaceStore::readMemory(dir.path(), room), edited);
    }

    void missingBoardMeansEmptyBoard()
    {
        QTemporaryDir dir;
        auto ws = createExampleWorkspace(QStringLiteral("No board"));
        QVERIFY(WorkspaceStore::save(*ws, dir.path()));
        QVERIFY(QFile::remove(
            WorkspaceStore::boardFile(dir.path(), QStringLiteral("example-python-script"))));

        const auto loaded = WorkspaceStore::load(dir.path());
        QVERIFY2(loaded.ok(), qPrintable(loaded.error));
        QVERIFY(loaded.workspace->tasks().isEmpty());
    }

    void reportsDamagedFiles_data()
    {
        QTest::addColumn<QByteArray>("contents");
        QTest::addColumn<QString>("expected");
        QTest::newRow("not json") << QByteArray("{ this is not json")
                                  << QStringLiteral("is not valid JSON");
        QTest::newRow("not an object")
            << QByteArray("[1, 2, 3]") << QStringLiteral("does not contain a JSON object");
        QTest::newRow("wrong format")
            << QByteArray(R"({"format": "something-else", "formatVersion": 1})")
            << QStringLiteral("is not a Thunderhead workspace file");
        QTest::newRow("no version") << QByteArray(R"({"format": "thunderhead-workspace"})")
                                    << QStringLiteral("has no valid format version");
        QTest::newRow("newer version")
            << QByteArray(R"({"format": "thunderhead-workspace", "formatVersion": 99})")
            << QStringLiteral("newer version");
        QTest::newRow("no thunderhead room") << QByteArray(
            R"({"format": "thunderhead-workspace", "formatVersion": 1,
                             "rooms": []})") << QStringLiteral("Thunderhead's room is missing");
        QTest::newRow("unknown enum")
            << QByteArray(R"({"format": "thunderhead-workspace", "formatVersion": 1,
                             "rooms": [{"id": "thunderhead", "name": "T", "kind": "castle"}]})")
            << QStringLiteral("unknown value");
        QTest::newRow("wrong type")
            << QByteArray(R"({"format": "thunderhead-workspace", "formatVersion": 1,
                             "rooms": [{"id": "thunderhead", "name": 7, "kind": "thunderhead"}]})")
            << QStringLiteral("must be text");
        QTest::newRow("dangling hallway")
            << QByteArray(R"({"format": "thunderhead-workspace", "formatVersion": 1,
                             "rooms": [{"id": "thunderhead", "name": "T", "kind": "thunderhead"}],
                             "hallways": [{"id": "h1", "roomA": "thunderhead", "roomB": "gone"}]})")
            << QStringLiteral("must connect two existing rooms");
        QTest::newRow("path traversal id")
            << QByteArray(R"({"format": "thunderhead-workspace", "formatVersion": 1,
                             "rooms": [{"id": "thunderhead", "name": "T", "kind": "thunderhead"},
                                       {"id": "../../evil", "name": "E", "kind": "project"}]})")
            << QStringLiteral("not a valid room id");
        QTest::newRow("duplicate ids")
            << QByteArray(R"({"format": "thunderhead-workspace", "formatVersion": 1,
                             "rooms": [{"id": "thunderhead", "name": "T", "kind": "thunderhead"},
                                       {"id": "a", "name": "A", "kind": "project"},
                                       {"id": "a", "name": "B", "kind": "project"}]})")
            << QStringLiteral("share the id");
    }

    void reportsDamagedFiles()
    {
        QFETCH(QByteArray, contents);
        QFETCH(QString, expected);
        QTemporaryDir dir;
        QVERIFY(writeText(WorkspaceStore::workspaceFile(dir.path()), contents));

        const auto loaded = WorkspaceStore::load(dir.path());
        QVERIFY(!loaded.ok());
        QVERIFY2(loaded.error.contains(expected), qPrintable(loaded.error));
    }

    void reportsDamagedBoard()
    {
        QTemporaryDir dir;
        auto ws = createExampleWorkspace(QStringLiteral("Bad board"));
        QVERIFY(WorkspaceStore::save(*ws, dir.path()));
        const QString boardPath
            = WorkspaceStore::boardFile(dir.path(), QStringLiteral("example-python-script"));

        QJsonObject board = readJson(boardPath);
        QJsonArray tasks = board.value(QStringLiteral("tasks")).toArray();
        QJsonObject first = tasks.at(0).toObject();
        first.insert(QStringLiteral("status"), QStringLiteral("finished-ish"));
        tasks.replace(0, first);
        board.insert(QStringLiteral("tasks"), tasks);
        QVERIFY(writeJson(boardPath, board));

        const auto loaded = WorkspaceStore::load(dir.path());
        QVERIFY(!loaded.ok());
        QVERIFY2(loaded.error.contains(QStringLiteral("status")), qPrintable(loaded.error));
    }

    void boardForAnotherRoomIsRejected()
    {
        QTemporaryDir dir;
        auto ws = createExampleWorkspace(QStringLiteral("Swapped"));
        QVERIFY(WorkspaceStore::save(*ws, dir.path()));
        const QString boardPath
            = WorkspaceStore::boardFile(dir.path(), QStringLiteral("example-python-script"));
        QJsonObject board = readJson(boardPath);
        board.insert(QStringLiteral("roomId"), QStringLiteral("example-research"));
        QVERIFY(writeJson(boardPath, board));

        QVERIFY(!WorkspaceStore::load(dir.path()).ok());
    }

    void missingFolderFails()
    {
        const auto loaded = WorkspaceStore::load(QStringLiteral("/definitely/not/here"));
        QVERIFY(!loaded.ok());
        QVERIFY(!WorkspaceStore::isWorkspaceDir(QStringLiteral("/definitely/not/here")));
    }

    void defaultDirIsSafe_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("folder");
        QTest::newRow("plain") << QStringLiteral("My Workspace") << QStringLiteral("My Workspace");
        QTest::newRow("slashes") << QStringLiteral("a/b\\c") << QStringLiteral("a-b-c");
        QTest::newRow("dots") << QStringLiteral("../..") << QStringLiteral("-");
        QTest::newRow("reserved chars") << QStringLiteral("x:y*?") << QStringLiteral("x-y-");
        QTest::newRow("empty") << QString() << QStringLiteral("workspace");
        QTest::newRow("windows device name") << QStringLiteral("con") << QStringLiteral("con_");
    }

    void defaultDirIsSafe()
    {
        QFETCH(QString, name);
        QFETCH(QString, folder);
        const QString dir = WorkspaceStore::defaultDirFor(name);
        QCOMPARE(QFileInfo(dir).fileName(), folder);
        QCOMPARE(
            QFileInfo(dir).absolutePath(), QDir(WorkspaceStore::workspacesRoot()).absolutePath());
    }

    void memoryHelpers()
    {
        Room r;
        r.name = QStringLiteral("Proj");
        const QString text = ProjectMemory::initialText(r);
        for (const char* heading : { ProjectMemory::kGoal, ProjectMemory::kCurrentState,
                 ProjectMemory::kDone, ProjectMemory::kNext, ProjectMemory::kDecisions })
            QVERIFY(text.contains(QStringLiteral("## ") + QString::fromLatin1(heading)));
        QVERIFY(!ProjectMemory::exceedsCap(text));
        QVERIFY(ProjectMemory::exceedsCap(
            QString(ProjectMemory::kDefaultCapBytes + 1, QLatin1Char('x'))));
        QCOMPARE(
            ProjectMemory::section(QStringLiteral("## A\none\n## B\ntwo\n"), QStringLiteral("B")),
            QStringLiteral("two"));
        QVERIFY(ProjectMemory::section(text, QStringLiteral("Nope")).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestWorkspaceStore)
#include "tst_workspacestore.moc"
