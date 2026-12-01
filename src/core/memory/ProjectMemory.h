#pragma once

#include <QString>

namespace thunderhead::core {

struct Room;

// A project's running summary: what exists, what was done, what comes next,
// and the decisions that constrain it. This replaces storing full transcripts.
//
// The app adds a line to "Done (recent)" whenever a task finishes, dropping
// the oldest lines there if the file would pass its cap. When it gets close
// to the cap, the Thunderhead is asked to condense it (update_project_memory).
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
    // Past three quarters of the cap: time to condense.
    static bool nearCap(const QString& text, qsizetype capBytes = kDefaultCapBytes);

    // The text with a section's body replaced (the section is added at the
    // end if it is missing).
    static QString withSection(const QString& text, const QString& heading, const QString& body);
    // The text with "- <entry>" added to "Done (recent)". While the result
    // would pass the cap, the oldest entries there are dropped (the newest is
    // always kept).
    static QString withDoneEntry(
        const QString& text, const QString& entry, qsizetype capBytes = kDefaultCapBytes);
};

} // namespace thunderhead::core
