#include "core/AppInfo.h"
#include "gui/MainWindow.h"

#include <QApplication>

int main(int argc, char* argv[])
{
    using thunderhead::core::AppInfo;

    QApplication app(argc, argv);
    QApplication::setApplicationName(AppInfo::applicationId());
    QApplication::setApplicationDisplayName(AppInfo::name());
    QApplication::setApplicationVersion(AppInfo::versionString());
    QApplication::setOrganizationName(AppInfo::organizationName());

    thunderhead::gui::MainWindow window;
    window.restoreLayout();
    window.show();
    window.openStartupWorkspace();

    return QApplication::exec();
}
