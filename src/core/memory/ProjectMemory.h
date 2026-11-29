#pragma once

#include <QString>

namespace thunderhead::core {

struct Room;

// A project's running summary: what exists, what was done, what comes next,
// and the decisions that constrain it. This replaces storing full transcripts.
//
// M1 only creates, reads and writes the file. Updating it from finished tasks
// and condensing it near the size cap arrive with the Thunderhead (M5).
class ProjectMemory {
public:
    static constexpr qsizetype kDefaultCapBytes = 8 * 1024;

    // The starting text for a new project.
    static QString initialText(const Room& room);

    // Section headings, in order. Kept stable: agents and the Thunderhead
    // locate sections by these names.
    static constexpr const char* kGoal = "Goal";
    static constexpr const char* kCurrentState = "Current state";
    static constexpr const char* kDone = "Done (recent)";
    static constexpr const char* kNext = "Next";
    static constexpr const char* kDecisions = "Decisions & constraints";

    // Text of one "## <heading>" section, without the heading; empty if absent.
    static QString section(const QString& text, const QString& heading);

    // Size in bytes as stored (UTF-8).
    static qsizetype sizeBytes(const QString& text);
    static bool exceedsCap(const QString& text, qsizetype capBytes = kDefaultCapBytes);
};

} // namespace thunderhead::core
