// Several devices at once: the shell's device list (ConnectedDevices), instrument availability,
// per-instrument device binding with its session round trip, and the ResourceArbiter per device.
// Two simulated PPK2s come from LMB_PPK2_SIMULATORS=2 (set by the test's CMake environment).
#include <mybench/connecteddevices.h>
#include <mybench/devicehub.h>
#include <mybench/framework.h>
#include <mybench/lmbhub.h>

#include <bench/lmb.h>

#include <QJsonObject>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <chrono>

using namespace mybench;
using namespace Qt::StringLiterals;

// An instrument on a libmybench device that streams current: runs until stopped.
class LmbInstrument : public InstrumentController
{
    Q_OBJECT
public:
    explicit LmbInstrument(const QString& id, const QStringList& facets = {u"current-stream"_s})
        : InstrumentController(id)
    {
        setUsesLmbDevice(true);
        setRequiredFacets(facets);
        setRequiredDeviceResources({u"stream"_s});
    }
    ~LmbInstrument() override { shutdown(); }
    void status(const QString& text) { setDeviceStatus(text); }

protected:
    WorkerFunction createWorker() override
    {
        const auto device = lmbDevice();
        if (!device)
            throw mydaq::DeviceError(mydaq::DeviceError::NotConnected, {});
        const bool burst = m_burst;
        return [device, burst](WorkerContext& ctx) {
            if (burst)
                ctx.addSamples(150000);   // what a device had buffered before the run
            // 100 kS/s by the clock, not by the sleeps (they overshoot on slow CI runners).
            using Clock = std::chrono::steady_clock;
            auto counted = Clock::now();
            while (!ctx.stopRequested()) {
                if (burst) {
                    const qint64 n = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - counted).count() / 10;
                    ctx.addSamples(n);
                    counted += std::chrono::microseconds(n * 10);
                }
                if (!ctx.sleepMs(10))
                    break;
            }
        };
    }

public:
    bool m_burst = false;
};

// A myDAQ instrument (analog input).
class MydaqInstrument : public InstrumentController
{
    Q_OBJECT
public:
    explicit MydaqInstrument(const QString& id) : InstrumentController(id)
    {
        setRequiredResources(ResourceArbiter::AnalogInput);
    }
    ~MydaqInstrument() override { shutdown(); }

protected:
    WorkerFunction createWorker() override
    {
        return [](WorkerContext& ctx) {
            while (!ctx.stopRequested()) {
                if (!ctx.sleepMs(10))
                    break;
            }
        };
    }
};

class TestMultiDevice : public QObject
{
    Q_OBJECT

    QTemporaryDir m_settingsDir;

    static LmbHub* hub() { return LmbHub::instance(); }

private slots:
    void initTestCase()
    {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
        QCoreApplication::setOrganizationName(u"MYBENCH-test"_s);
        QCoreApplication::setApplicationName(u"tst_multidevice"_s);
        if (!hub()->isAvailable())
            QSKIP("built without libmybench");
        QTRY_VERIFY_WITH_TIMEOUT(hub()->devices()->count() >= 2, 5000);
        QVERIFY(DeviceHub::instance()->isConnected());

        InstrumentRegistry* registry = InstrumentRegistry::instance();
        registry->registerInstrument({.id = u"tmy"_s, .title = u"Test myDAQ"_s, .shortTitle = u"My"_s,
                                      .module = u"Test.My"_s, .order = 1,
                                      .createController = [] { return new MydaqInstrument(u"tmy"_s); }});
        registry->registerInstrument({.id = u"tlmb"_s, .title = u"Test Profiler"_s, .shortTitle = u"Prof"_s,
                                      .module = u"Test.Lmb"_s, .order = 2, .requiredFacets = {u"current-stream"_s},
                                      .createController = [] { return new LmbInstrument(u"tlmb"_s); }});
        registry->registerInstrument({.id = u"tlogic"_s, .title = u"Test Analyzer"_s, .shortTitle = u"Ana"_s,
                                      .module = u"Test.Logic"_s, .order = 3,
                                      .requiredFacets = {u"current-stream"_s, u"digital-io"_s},
                                      .createController = [] { return new LmbInstrument(u"tlogic"_s, {u"current-stream"_s, u"digital-io"_s}); }});
        registry->createAll();
    }

    void cleanupTestCase() { InstrumentRegistry::instance()->shutdown(); }

    void connectedDevicesListsEveryDevice()
    {
        ConnectedDevices* devices = ConnectedDevices::instance();
        devices->refresh();
        QCOMPARE(devices->count(), 3);   // the simulated myDAQ and two simulated PPK2s
        QVERIFY(devices->hasMydaq());
        const QVariantMap mydaq = devices->device(DeviceHub::instance()->currentId());
        QCOMPARE(mydaq.value(u"kind"_s).toString(), u"mydaq"_s);
        QCOMPARE(mydaq.value(u"state"_s).toString(), u"connected"_s);
        const QVariantMap ppk = devices->device(u"sim:ppk2"_s);
        QCOMPARE(ppk.value(u"kind"_s).toString(), u"lmb"_s);
        QCOMPARE(ppk.value(u"name"_s).toString(), u"Simulated PPK2"_s);
        QVERIFY(ppk.value(u"facets"_s).toStringList().contains(u"current-stream"_s));
        QCOMPARE(devices->device(u"sim:ppk2:2"_s).value(u"name"_s).toString(), u"Simulated PPK2 (2)"_s);
        QVERIFY(devices->device(u"nothing"_s).isEmpty());
        QVERIFY(devices->overviewText().contains(u"Simulated PPK2"_s));
        QVERIFY(devices->overviewText().contains(u"Simulated PPK2 (2)"_s));
        QCOMPARE(devices->rowCount(), 3);
    }

    void focusedDeviceFollowsTheInstrument()
    {
        ConnectedDevices* devices = ConnectedDevices::instance();
        devices->setFocusedInstrument(u"tmy"_s);
        QCOMPARE(devices->focusedDevice().value(u"kind"_s).toString(), u"mydaq"_s);
        QVERIFY(devices->statusLine().isEmpty());   // the myDAQ instruments keep the resource summary

        devices->setFocusedInstrument(u"tlmb/view"_s);   // a view belongs to its instrument
        QCOMPARE(devices->focusedInstrument(), u"tlmb"_s);
        const QVariantMap focus = devices->focusedDevice();
        QCOMPARE(focus.value(u"kind"_s).toString(), u"lmb"_s);
        QVERIFY(focus.value(u"name"_s).toString().startsWith(u"Simulated PPK2"_s));
        QVERIFY2(devices->statusLine().endsWith(u"· idle"_s), qPrintable(devices->statusLine()));

        auto* c = qobject_cast<LmbInstrument*>(InstrumentRegistry::instance()->controller(u"tlmb"_s));
        c->run();
        QTRY_COMPARE(c->state(), InstrumentController::Running);
        c->status(u"streaming 100 kS/s"_s);
        devices->refresh();
        QVERIFY2(devices->statusLine().endsWith(u"· streaming 100 kS/s"_s), qPrintable(devices->statusLine()));
        // The device card shows what runs on it, the other PPK2 stays idle.
        const QVariantMap running = devices->device(c->deviceId());
        QCOMPARE(running.value(u"activity"_s).toString(), u"streaming 100 kS/s"_s);
        QCOMPARE(running.value(u"stateText"_s).toString(), u"Streaming 100 kS/s"_s);
        QVERIFY(running.value(u"instruments"_s).toStringList().contains(u"Test Profiler"_s));
        // No focused instrument (the Overview): the running device is summarised.
        devices->setFocusedInstrument({});
        QVERIFY2(devices->statusLine().endsWith(u"· streaming 100 kS/s"_s), qPrintable(devices->statusLine()));
        c->stop();
        QTRY_VERIFY(c->isIdle());
        c->status({});
        devices->refresh();
        QVERIFY2(devices->statusLine().isEmpty(), qPrintable(devices->statusLine()));   // "Device idle" in the bar
    }

    void availabilityFollowsTheDevices()
    {
        ConnectedDevices* devices = ConnectedDevices::instance();
        QVERIFY(devices->instrumentAvailable(u"tmy"_s));
        QVERIFY(devices->instrumentAvailable(u"tlmb"_s));
        QVERIFY(devices->unavailableReason(u"tlmb"_s).isEmpty());
        // No listed device has digital-io: greyed out, with what it needs.
        QVERIFY(!devices->instrumentAvailable(u"tlogic"_s));
        QVERIFY2(devices->unavailableReason(u"tlogic"_s).contains(u"digital-io"_s), qPrintable(devices->unavailableReason(u"tlogic"_s)));

        InstrumentRegistry* registry = InstrumentRegistry::instance();
        const int row = registry->indexOf(u"tlogic"_s);
        QCOMPARE(registry->data(registry->index(row), InstrumentRegistry::AvailableRole).toBool(), false);
        QVERIFY(!registry->data(registry->index(row), InstrumentRegistry::UnavailableReasonRole).toString().isEmpty());
        QCOMPARE(registry->data(registry->index(registry->indexOf(u"tlmb"_s)), InstrumentRegistry::AvailableRole).toBool(), true);

        // Unplug the (simulated) myDAQ: its instruments are not available, the profiler is.
        QSignalSpy changed(devices, &ConnectedDevices::changed);
        DeviceHub::instance()->setSimulatorPlugged(false);
        QTRY_VERIFY(!devices->mydaqConnected());
        QVERIFY(!devices->instrumentAvailable(u"tmy"_s));
        QVERIFY2(devices->unavailableReason(u"tmy"_s).contains(u"myDAQ"_s), qPrintable(devices->unavailableReason(u"tmy"_s)));
        QVERIFY(devices->instrumentAvailable(u"tlmb"_s));
        QTRY_VERIFY(changed.count() >= 1);   // announced once the event loop runs
        DeviceHub::instance()->setSimulatorPlugged(true);
        QTRY_VERIFY(devices->mydaqConnected());
        QVERIFY(devices->instrumentAvailable(u"tmy"_s));
    }

    void oneCandidateBindsByItself()
    {
        // tlogic needs a facet nobody has: no candidate, no binding.
        auto* none = InstrumentRegistry::instance()->controller(u"tlogic"_s);
        QVERIFY(none->deviceId().isEmpty());
        QVERIFY(!none->deviceConnected());
        QVERIFY(!none->canRun());
    }

    void bindingPicksADeviceAndFollowsThePicker()
    {
        auto* c = InstrumentRegistry::instance()->controller(u"tlmb"_s);
        hub()->select(u"sim:ppk2"_s);
        QCOMPARE(c->deviceId(), u"sim:ppk2"_s);          // automatic: the Device menu's choice
        QVERIFY(c->boundDeviceId().isEmpty());
        QCOMPARE(c->deviceCandidates().size(), 2);
        QVERIFY(c->deviceConnected());
        QVERIFY(hub()->device(u"sim:ppk2"_s));

        QSignalSpy bound(c, &InstrumentController::deviceBindingChanged);
        c->setBoundDeviceId(u"sim:ppk2:2"_s);
        QCOMPARE(c->deviceId(), u"sim:ppk2:2"_s);
        QCOMPARE(c->deviceName(), u"Simulated PPK2 (2)"_s);
        QVERIFY(bound.count() >= 1);
        QVERIFY2(hub()->device(u"sim:ppk2:2"_s), "the bound device is open");
        QVERIFY(c->lmbDevice());
        QCOMPARE(c->lmbDevice()->info().id, u"sim:ppk2:2"_s);
        QVERIFY(c->canRun());

        // Changing the binding under a run stops it.
        c->run();
        QTRY_COMPARE(c->state(), InstrumentController::Running);
        c->setBoundDeviceId(u"sim:ppk2"_s);
        QTRY_VERIFY(c->isIdle());
        QCOMPARE(c->deviceId(), u"sim:ppk2"_s);
        c->setBoundDeviceId({});
    }

    void bindingSurvivesASessionRoundTrip()
    {
        auto* c = InstrumentRegistry::instance()->controller(u"tlmb"_s);
        c->setBoundDeviceId(u"sim:ppk2:2"_s);
        const QJsonObject saved = c->saveSettings();
        QCOMPARE(saved.value(u"device"_s).toObject().value(u"id"_s).toString(), u"sim:ppk2:2"_s);
        QCOMPARE(saved.value(u"device"_s).toObject().value(u"family"_s).toString(), u"ppk2"_s);

        c->setBoundDeviceId({});
        QVERIFY(c->boundDeviceId().isEmpty());
        c->restoreSettings(saved);
        QCOMPARE(c->boundDeviceId(), u"sim:ppk2:2"_s);
        QCOMPARE(c->deviceId(), u"sim:ppk2:2"_s);

        // A whole session carries it per instrument.
        const QJsonObject session = SessionManager::instance()->toJson();
        QCOMPARE(session.value(u"instruments"_s).toObject().value(u"tlmb"_s).toObject().value(u"settings"_s).toObject()
                     .value(u"device"_s).toObject().value(u"id"_s).toString(), u"sim:ppk2:2"_s);
        c->setBoundDeviceId({});
        QVERIFY(SessionManager::instance()->fromJson(session));
        QCOMPARE(c->boundDeviceId(), u"sim:ppk2:2"_s);

        // A device this machine has never seen: automatic again, and the user is told.
        QJsonObject foreign = saved;
        foreign.insert(u"device"_s, QJsonObject{{u"id"_s, u"ppk2:ELSEWHERE"_s}, {u"name"_s, u"PPK2 (ELSEWHERE)"_s}});
        c->restoreSettings(foreign);
        QVERIFY(c->boundDeviceId().isEmpty());
        QVERIFY(!c->deviceId().isEmpty());
        QVERIFY(c->deviceConnected());

        // A session without a binding (older, or never chosen) means automatic.
        c->setBoundDeviceId(u"sim:ppk2:2"_s);
        QJsonObject plain = saved;
        plain.remove(u"device"_s);
        c->restoreSettings(plain);
        QVERIFY(c->boundDeviceId().isEmpty());
        // resetSettings() is the same.
        c->setBoundDeviceId(u"sim:ppk2:2"_s);
        c->resetSettings();
        QVERIFY(c->boundDeviceId().isEmpty());
    }

    void arbiterIsPerDevice()
    {
        // Two instruments of the same kind, on different devices, never block each other; on the same
        // device the later one pauses the earlier. A myDAQ instrument conflicts with neither.
        LmbInstrument a(u"arb-a"_s), b(u"arb-b"_s);
        MydaqInstrument m(u"arb-m"_s);
        a.initialize();
        b.initialize();
        m.initialize();
        a.setBoundDeviceId(u"sim:ppk2"_s);
        b.setBoundDeviceId(u"sim:ppk2:2"_s);
        ResourceArbiter* arbiter = ResourceArbiter::instance();
        QVERIFY(arbiter->conflicts(&a).isEmpty());

        a.run();
        QTRY_COMPARE(a.state(), InstrumentController::Running);
        QCOMPARE(arbiter->deviceHolder(u"sim:ppk2"_s, u"stream"_s), &a);
        QVERIFY(arbiter->deviceHolder(u"sim:ppk2:2"_s, u"stream"_s) == nullptr);
        QVERIFY(arbiter->conflicts(&b).isEmpty());
        QVERIFY(arbiter->conflicts(&m).isEmpty());
        b.run();
        QTRY_COMPARE(b.state(), InstrumentController::Running);
        QCOMPARE(a.state(), InstrumentController::Running);   // not paused: another device
        QCOMPARE(arbiter->deviceHolder(u"sim:ppk2:2"_s, u"stream"_s), &b);
        m.run();
        QTRY_COMPARE(m.state(), InstrumentController::Running);
        QCOMPARE(a.state(), InstrumentController::Running);
        QCOMPARE(b.state(), InstrumentController::Running);

        // The holders list names the device.
        bool seen = false;
        for (const QVariant& h : arbiter->holders()) {
            const QVariantMap map = h.toMap();
            if (map.value(u"deviceId"_s).toString() == u"sim:ppk2:2"_s) {
                seen = true;
                QCOMPARE(map.value(u"instrumentId"_s).toString(), u"arb-b"_s);
                QCOMPARE(map.value(u"deviceName"_s).toString(), u"Simulated PPK2 (2)"_s);
            }
        }
        QVERIFY(seen);

        // Now b moves to a's device while both run: b stops (the device changes), then starting it pauses a.
        b.stop();
        QTRY_VERIFY(b.isIdle());
        b.setBoundDeviceId(u"sim:ppk2"_s);
        QVERIFY(arbiter->conflicts(&b).contains(&a));
        b.run();
        QTRY_COMPARE(b.state(), InstrumentController::Running);
        QTRY_VERIFY(a.isPaused());
        QVERIFY2(a.pauseReason().contains(u"stream"_s), qPrintable(a.pauseReason()));
        QCOMPARE(arbiter->deviceHolder(u"sim:ppk2"_s, u"stream"_s), &b);
        QVERIFY(arbiter->deviceHolder(u"sim:ppk2:2"_s, u"stream"_s) == nullptr);   // a gave it up

        a.stop();
        b.stop();
        m.stop();
        QTRY_VERIFY(a.isIdle() && b.isIdle() && m.isIdle());
        QVERIFY(!arbiter->anyHeld());
    }

    void throughputIsTheStreamRateNotTheBacklog()
    {
        LmbInstrument a(u"tp-a"_s);
        a.initialize();
        a.m_burst = true;
        a.run();
        QTRY_COMPARE(a.state(), InstrumentController::Running);
        QTest::qWait(1500);   // the first window (with the backlog) is not published
        QCOMPARE(a.throughput(), 0.0);
        QTRY_VERIFY_WITH_TIMEOUT(a.throughput() > 0, 3000);
        QVERIFY2(std::abs(a.throughput() - 100000) < 15000, qPrintable(QString::number(a.throughput())));
        a.stop();
        QTRY_VERIFY(a.isIdle());
        QCOMPARE(a.throughput(), 0.0);
    }

    void lostDeviceStopsOnlyItsInstruments()
    {
        LmbInstrument a(u"lost-a"_s), b(u"lost-b"_s);
        a.initialize();
        b.initialize();
        a.setBoundDeviceId(u"sim:ppk2"_s);
        b.setBoundDeviceId(u"sim:ppk2:2"_s);
        a.run();
        b.run();
        QTRY_COMPARE(a.state(), InstrumentController::Running);
        QTRY_COMPARE(b.state(), InstrumentController::Running);

        auto* sim = hub()->device(u"sim:ppk2:2"_s)->simControl();
        QVERIFY(sim);
        sim->disconnect();
        QTRY_VERIFY_WITH_TIMEOUT(b.interruptedByDisconnect(), 6000);
        QTRY_VERIFY(b.isIdle());
        QCOMPARE(a.state(), InstrumentController::Running);   // the other device is untouched
        QVERIFY(!a.interruptedByDisconnect());
        QVERIFY2(b.errorText().contains(u"disconnected"_s) || b.errorText().isEmpty(), qPrintable(b.errorText()));
        a.stop();
        QTRY_VERIFY(a.isIdle());
        // The simulator is listed again at the next poll: a new device object, the binding still there.
        QTRY_VERIFY_WITH_TIMEOUT(b.deviceConnected(), 6000);
        QCOMPARE(b.deviceId(), u"sim:ppk2:2"_s);
    }
};

QTEST_MAIN(TestMultiDevice)
#include "tst_multidevice.moc"
