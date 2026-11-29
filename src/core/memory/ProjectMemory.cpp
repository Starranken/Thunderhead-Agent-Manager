#include "core/memory/ProjectMemory.h"

#include "core/model/Entities.h"

#include <QStringList>

namespace thunderhead::core {

QString ProjectMemory::initialText(const Room& room)
{
    const QString goal = room.description.trimmed().isEmpty() ? QStringLiteral("_Not set yet._")
                                                              : room.description;
    const QString none = QStringLiteral("_Nothing yet._");

    QStringList lines;
    lines << QStringLiteral("# %1").arg(room.name) << QString();
    auto addSection = [&lines](const char* heading, const QString& body) {
        lines << QStringLiteral("## %1").arg(QString::fromLatin1(heading)) << body << QString();
    };
    addSection(kGoal, goal);
    addSection(kCurrentState, none);
    addSection(kDone, none);
    addSection(kNext, none);
    addSection(kDecisions, none);
    return lines.join(QLatin1Char('\n'));
}

QString ProjectMemory::section(const QString& text, const QString& heading)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    const QString wanted = QStringLiteral("## ") + heading;

    QStringList body;
    bool inside = false;
    for (const QString& line : lines) {
        if (line.startsWith(QStringLiteral("## "))) {
            if (inside)
                break;
            inside = line.trimmed() == wanted;
            continue;
        }
        if (inside)
            body << line;
    }
    return body.join(QLatin1Char('\n')).trimmed();
}

qsizetype ProjectMemory::sizeBytes(const QString& text)
{
    return text.toUtf8().size();
}

bool ProjectMemory::exceedsCap(const QString& text, qsizetype capBytes)
{
    return sizeBytes(text) > capBytes;
}

} // namespace thunderhead::core
