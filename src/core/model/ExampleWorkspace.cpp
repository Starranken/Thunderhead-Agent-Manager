#include "core/model/ExampleWorkspace.h"

#include "core/model/Workspace.h"

#include <QCoreApplication>

namespace thunderhead::core {

namespace {

QString tr(const char* text)
{
    return QCoreApplication::translate("ExampleWorkspace", text);
}

// Adds an item that is known to be valid; a failure here is a programming error.
template <typename T>
void mustAdd(bool (Workspace::*add)(T&, QString*), Workspace& workspace, T item)
{
    QString error;
    if (!(workspace.*add)(item, &error))
        qFatal("createExampleWorkspace: %s", qPrintable(error));
}

} // namespace

std::unique_ptr<Workspace> createExampleWorkspace(const QString& name)
{
    auto workspace = Workspace::createDefault(name);
    Workspace& ws = *workspace;

    Room script;
    script.id = QStringLiteral("example-python-script");
    script.name = tr("Python Script");
    script.description = tr("Write a small Python command-line script with tests, in a local "
                            "folder, and make the tests pass.");
    script.position = QPoint(18, 0); // east of the Thunderhead room
    mustAdd(&Workspace::addRoom, ws, script);

    Room research;
    research.id = QStringLiteral("example-research");
    research.name = tr("Research");
    research.description = tr("Look up anything the script team needs, and report back.");
    research.position = QPoint(18, 14); // branches off the script room
    mustAdd(&Workspace::addRoom, ws, research);

    ws.connectRooms(Workspace::thunderheadRoomId(), script.id);
    ws.connectRooms(script.id, research.id);

    auto makeAgent
        = [&](const char* id, const QString& agentName, const char* role, const QString& provider,
              const QString& model, const QString& room, QStringList skills) {
              Agent agent;
              agent.id = QString::fromLatin1(id);
              agent.name = agentName;
              agent.roleId = QString::fromLatin1(role);
              agent.provider = { provider, model };
              agent.roomId = room;
              agent.skillTags = std::move(skills);
              // Confined to its own project folder; no commands or network until the
              // Thunderhead grants them.
              agent.permissions.gitActions
                  = { QStringLiteral("status"), QStringLiteral("diff"), QStringLiteral("log") };
              mustAdd(&Workspace::addAgent, ws, agent);
          };
    makeAgent("example-ada", tr("Ada"), "coder", QStringLiteral("ollama"),
        QStringLiteral("qwen2.5-coder:14b"), script.id,
        { QStringLiteral("python"), QStringLiteral("cli") });
    makeAgent("example-grace", tr("Grace"), "tester", QStringLiteral("ollama"),
        QStringLiteral("qwen2.5-coder:7b"), script.id,
        { QStringLiteral("python"), QStringLiteral("testing") });
    makeAgent("example-hopper", tr("Hopper"), "reviewer", QStringLiteral("polystrata"), QString(),
        script.id, { QStringLiteral("code-review") });
    makeAgent("example-lovelace", tr("Lovelace"), "researcher", QStringLiteral("ollama"),
        QStringLiteral("llama3.1:8b"), research.id, { QStringLiteral("research") });

    auto makeTask = [&](const char* id, const QString& title, const QString& description,
                        TaskStatus status, const char* assignee) {
        Task task;
        task.id = QString::fromLatin1(id);
        task.roomId = script.id;
        task.title = title;
        task.description = description;
        task.status = status;
        task.assigneeId = assignee ? QString::fromLatin1(assignee) : QString();
        mustAdd(&Workspace::addTask, ws, task);
    };
    makeTask("example-task-plan", tr("Plan the script"),
        tr("Decide what the script does, its arguments and its output."), TaskStatus::Done,
        "example-ada");
    makeTask("example-task-write", tr("Write the script"),
        tr("Implement the script in a single Python file."), TaskStatus::InProgress, "example-ada");
    makeTask("example-task-test", tr("Write tests"),
        tr("Write pytest tests covering normal use and bad input."), TaskStatus::Todo,
        "example-grace");
    makeTask("example-task-review", tr("Review"), tr("Review the script and tests before done."),
        TaskStatus::Backlog, nullptr);

    return workspace;
}

} // namespace thunderhead::core
