#include "core/AppInfo.h"

#include <QTest>

using thunderhead::core::AppInfo;

class TestAppInfo : public QObject {
    Q_OBJECT
private slots:
    void versionStringMatchesVersionNumber()
    {
        QVERIFY(!AppInfo::version().isNull());
        QCOMPARE(AppInfo::version().toString(), AppInfo::versionString());
    }

    void identifiersAreStable()
    {
        // Changing these would orphan users' settings and app data.
        QCOMPARE(AppInfo::applicationId(), QStringLiteral("thunderhead-agent-manager"));
        QCOMPARE(AppInfo::organizationName(), QStringLiteral("Thunderhead"));
        QVERIFY(!AppInfo::name().isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestAppInfo)
#include "tst_appinfo.moc"
