#include "core/model/ExampleWorkspace.h"
#include "core/model/Topology.h"
#include "core/model/Workspace.h"
#include "core/runtime/ActivityMonitor.h"

#include <QSignalSpy>
#include <QTest>

using namespace thunderhead::core;

class TestActivityMonitor : public QObject {
    Q_OBJECT
private slots:
    void unknownAgentIsIdle()
    {
        ActivityMonitor monitor;
        QCOMPARE(monitor.activity(QStringLiteral("nobody")).state, AgentState::Idle);
        QVERIFY(monitor.activity(QStringLiteral("nobody")).recentOutput.isEmpty());
    }

    void setStateEmitsOnlyOnChange()
    {
        ActivityMonitor monitor;
        QSignalSpy spy(&monitor, &ActivityMonitor::stateChanged);
        monitor.setState(QStringLiteral("a"), AgentState::Thinking, QStringLiteral("hmm"));
        monitor.setState(QStringLiteral("a"), AgentState::Thinking, QStringLiteral("hmm"));
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.at(0).at(1).value<AgentState>(), AgentState::Thinking);
        monitor.setState(QStringLiteral("a"), AgentState::Thinking, QStringLiteral("still"));
        QCOMPARE(spy.size(), 2); // a new detail is a change
        QCOMPARE(monitor.activity(QStringLiteral("a")).detail, QStringLiteral("still"));
    }

    void outputIsSplitAndCapped()
    {
        ActivityMonitor monitor;
        QSignalSpy spy(&monitor, &ActivityMonitor::outputAppended);
        monitor.appendOutput(QStringLiteral("a"), QStringLiteral("one\ntwo\n"));
        QCOMPARE(monitor.activity(QStringLiteral("a")).recentOutput,
            QStringList({ QStringLiteral("one"), QStringLiteral("two") }));
        QCOMPARE(spy.at(0).at(1).toString(), QStringLiteral("one\ntwo"));

        for (int i = 0; i < ActivityMonitor::kOutputLineCap + 50; ++i)
            monitor.appendOutput(QStringLiteral("a"), QString::number(i));
        const QStringList lines = monitor.activity(QStringLiteral("a")).recentOutput;
        QCOMPARE(lines.size(), ActivityMonitor::kOutputLineCap);
        QCOMPARE(lines.constLast(), QString::number(ActivityMonitor::kOutputLineCap + 49));
    }

    void trafficIsForwarded()
    {
        ActivityMonitor monitor;
        QSignalSpy spy(&monitor, &ActivityMonitor::trafficReported);
        monitor.reportTraffic(QStringLiteral("h"), QStringLiteral("r"), TrafficKind::Artifact);
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.at(0).at(2).value<TrafficKind>(), TrafficKind::Artifact);
    }

    void clearResetsEverything()
    {
        ActivityMonitor monitor;
        QSignalSpy spy(&monitor, &ActivityMonitor::cleared);
        monitor.setState(QStringLiteral("a"), AgentState::Error);
        monitor.clear();
        QCOMPARE(spy.size(), 1);
        QCOMPARE(monitor.activity(QStringLiteral("a")).state, AgentState::Idle);
    }

    void stateNamesRoundTrip()
    {
        for (AgentState s : allAgentStates()) {
            AgentState back = AgentState::Idle;
            QVERIFY(fromName(nameOf(s), &back));
            QCOMPARE(back, s);
            QVERIFY(!displayName(s).isEmpty());
        }
        QCOMPARE(allAgentStates().size(), 8);
    }

    // Topology lives in core/model but is used for walking routes; tested here
    // alongside the rest of the runtime support.
    void routesFollowOpenHallways()
    {
        auto ws = createExampleWorkspace(QStringLiteral("Routes"));
        const QString hub = Workspace::thunderheadRoomId();
        const QString script = QStringLiteral("example-python-script");
        const QString research = QStringLiteral("example-research");

        QCOMPARE(roomRoute(*ws, research, hub), QStringList({ research, script, hub }));
        QCOMPARE(roomRoute(*ws, hub, hub), QStringList({ hub }));
        QVERIFY(roomRoute(*ws, hub, QStringLiteral("missing")).isEmpty());

        // Closing the only hallway cuts the route.
        Hallway h = *ws->hallway(hallwayBetween(*ws, script, research));
        h.open = false;
        QVERIFY(ws->updateHallway(h));
        QVERIFY(roomRoute(*ws, research, hub).isEmpty());

        // A direct hallway is preferred over a longer route.
        QVERIFY(!ws->connectRooms(research, hub).isEmpty());
        h.open = true;
        QVERIFY(ws->updateHallway(h));
        QCOMPARE(roomRoute(*ws, research, hub), QStringList({ research, hub }));
    }
};

QTEST_GUILESS_MAIN(TestActivityMonitor)
#include "tst_activitymonitor.moc"
