#pragma once

#include <QString>
#include <QVersionNumber>

namespace thunderhead::core {

// Static facts about the application: name, version, and identifiers used by
// QSettings / QStandardPaths. Kept in core so headless tools share them.
struct AppInfo {
    static QString name();
    static QString organizationName();
    static QString applicationId();
    static QVersionNumber version();
    static QString versionString();
    static QString homepage();
};

} // namespace thunderhead::core
