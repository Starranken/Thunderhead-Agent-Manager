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

bool ProjectMemory::nearCap(const QString& text, qsizetype capBytes)
{
    return sizeBytes(text) * 4 > capBytes * 3;
}

QString ProjectMemory::withSection(const QString& text, const QString& heading, const QString& body)
{
    QStringList lines = text.split(QLatin1Char('\n'));
    const QString wanted = QStringLiteral("## ") + heading;
    qsizetype start = -1;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines.at(i).trimmed() == wanted) {
            start = i;
            break;
        }
    }
    const QStringList bodyLines = body.trimmed().split(QLatin1Char('\n'));
    if (start < 0) {
        while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
            lines.removeLast();
        lines << QString() << wanted;
        lines += bodyLines;
        lines << QString();
        return lines.join(QLatin1Char('\n'));
    }
    qsizetype end = start + 1;
    while (end < lines.size() && !lines.at(end).startsWith(QStringLiteral("## ")))
        ++end;
    QStringList replacement = bodyLines;
    replacement << QString();
    lines.remove(start + 1, end - start - 1);
    for (qsizetype i = 0; i < replacement.size(); ++i)
        lines.insert(start + 1 + i, replacement.at(i));
    return lines.join(QLatin1Char('\n'));
}

QString ProjectMemory::withDoneEntry(const QString& text, const QString& entry, qsizetype capBytes)
{
    QStringList entries;
    for (const QString& line : section(text, QString::fromLatin1(kDone)).split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('_')))
            continue; // blank, or the "_Nothing yet._" placeholder
        entries << trimmed;
    }
    QString oneLine = entry.simplified();
    entries << QStringLiteral("- ") + oneLine;

    QString result = withSection(text, QString::fromLatin1(kDone), entries.join(QLatin1Char('\n')));
    while (exceedsCap(result, capBytes) && entries.size() > 1) {
        entries.removeFirst();
        result = withSection(text, QString::fromLatin1(kDone), entries.join(QLatin1Char('\n')));
    }
    return result;
}

} // namespace thunderhead::core
