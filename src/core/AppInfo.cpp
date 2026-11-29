#include "core/AppInfo.h"

#include "core/BuildInfo.h"

namespace thunderhead::core {

QString AppInfo::name()
{
    return QString::fromUtf8(build::kName);
}

QString AppInfo::organizationName()
{
    return QStringLiteral("Thunderhead");
}

QString AppInfo::applicationId()
{
    // Used for the app data folder and settings; keep it stable across releases.
    return QStringLiteral("thunderhead-agent-manager");
}

QVersionNumber AppInfo::version()
{
    return QVersionNumber(build::kVersionMajor, build::kVersionMinor, build::kVersionPatch);
}

QString AppInfo::versionString()
{
    return QString::fromUtf8(build::kVersion);
}

QString AppInfo::homepage()
{
    return QString::fromUtf8(build::kHomepage);
}

} // namespace thunderhead::core
