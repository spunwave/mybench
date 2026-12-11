// Unplugging the device while an instrument runs (simulator only). For every instrument: run it,
// pull the simulated myDAQ (SimDevice::setConnected(false)), check that the controller reports the
// loss and goes idle without an exception escaping, Stop, plug it back and run again. One more test
// pulls the device while several instruments run at once.
#include "aeqcontroller.h"
#include "bodecontroller.h"
#include "ctrcontroller.h"
#include "diocontroller.h"
#include "dmmcontroller.h"
#include "dsacontroller.h"
#include "gencontroller.h"
#include "logcontroller.h"
#include "scopecontroller.h"

#include <mybench/devicehub.h>
#include <mybench/resourcearbiter.h>

#include <mydaq/sim_device.h>

#ifdef MYBENCH_STABILITY_POWER
#include "powercontroller.h"

#include <mybench/lmbhub.h>

#include <bench/lmb.h>
#endif

#include <QDir>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <functional>

using namespace Qt::StringLiterals;
using namespace mybench;
using namespace mybench::instruments;

class TestUnplug : public QObject
{
    Q_OBJECT

    std::shared_ptr<mydaq::SimDevice> sim() const { return DeviceHub::instance()->simulator(); }

    void plug()
    {
        sim()->setConnected(true);
        QTRY_VERIFY_WITH_TIMEOUT(DeviceHub::instance()->isConnected(), 5000);
    }
    void unplug() { sim()->setConnected(false); }

    // Unplug while running; the controller must stop on its own, say why and stay usable.
    void checkLoss(InstrumentController& c)
    {
        QTRY_VERIFY_WITH_TIMEOUT(c.isIdle(), 8000);
        QVERIFY2(c.hasError() || c.interruptedByDisconnect(), qPrintable(c.title() + u": no report of the loss"_s));
        QVERIFY(!c.errorText().isEmpty());
        c.stop();   // stopping an idle instrument is harmless
        QVERIFY(c.isIdle());
    }

    // Run, wait for `ready`, unplug, check the loss, replug, run again and wait for `ready` again.
    void cycle(InstrumentController& c, const std::function<bool()>& ready, int readyMs = 10000)
    {
        c.run();
        QTRY_VERIFY_WITH_TIMEOUT(ready(), readyMs);
        QTest::qWait(150);
        unplug();
        checkLoss(c);
        if (QTest::currentTestFailed())
            return;
        // Running while the device is gone is refused quietly (no run, no crash).
        c.run();
        QVERIFY(c.isIdle());
        plug();
        c.clearError();
        QVERIFY(c.canRun());
        c.run();
        QTRY_VERIFY_WITH_TIMEOUT(c.isRunning(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(), readyMs);
        QVERIFY2(!c.hasError(), qPrintable(c.errorText()));
        c.stop();
        QTRY_VERIFY_WITH_TIMEOUT(c.isIdle(), 5000);
        QVERIFY2(!c.hasError(), qPrintable(c.errorText()));
    }

    // A readiness test: `frames` more acquisitions than when it was created.
    static std::function<bool()> frames(InstrumentController& c, int count = 3)
    {
        auto start = std::make_shared<int>(-1);
        return [&c, count, start] {
            if (*start < 0 || c.acquisitionCount() < *start)
                *start = c.acquisitionCount();
            return c.acquisitionCount() >= *start + count;
        };
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        InstrumentController::setRestoreSavedSettings(false);
        DeviceHub::instance()->select(u"sim:0"_s);
        QVERIFY(DeviceHub::instance()->isConnected());
    }

    void init()
    {
        plug();
        sim()->reset();
    }
    void cleanup() { plug(); }

    void scope()
    {
        ScopeController c;
        c.initialize();
        c.setTriggerType(ScopeController::Immediate);
        cycle(c, frames(c));
    }

    void scopeRoll()
    {
        ScopeController c;
        c.initialize();
        c.setTimePerDiv(0.2);
        c.setRollMode(true);
        cycle(c, frames(c, 2));
    }

    void dmm()
    {
        DmmController c;
        c.initialize();
        cycle(c, frames(c));
    }

    void dmmRecording()
    {
        QTemporaryDir dir;
        DmmController c;
        c.initialize();
        c.setLogFile(QUrl::fromLocalFile(dir.filePath(u"dmm.tsv"_s)));
        c.setRecording(true);
        cycle(c, frames(c));
        QVERIFY(QFileInfo(dir.filePath(u"dmm.tsv"_s)).size() > 0);
    }

    void bode()
    {
        BodeController c;
        c.initialize();
        cycle(c, frames(c, 2));
    }

    void dsa()
    {
        DsaController c;
        c.initialize();
        cycle(c, frames(c));
    }

    void logger()
    {
        QTemporaryDir dir;
        LogController c;
        c.initialize();
        c.setFolder(dir.path());
        c.setAi0Enabled(true);
        c.setAi1Enabled(true);
        c.setDmmEnabled(false);
        c.setRecordOnRun(true);
        cycle(c, frames(c, 2));
        QVERIFY(!QDir(dir.path()).entryList(QDir::Files).isEmpty());
    }

    void loggerWithDmm()
    {
        QTemporaryDir dir;
        LogController c;
        c.initialize();
        c.setFolder(dir.path());
        c.setAi0Enabled(false);
        c.setAi1Enabled(false);
        c.setDmmEnabled(true);
        cycle(c, frames(c, 2));
    }

    void aeq()
    {
        AeqController c;
        c.initialize();
        cycle(c, frames(c));
    }

    void counter()
    {
        CtrController c;
        c.initialize();
        cycle(c, frames(c));
    }

    void counterPulseTrain()
    {
        CtrController c;
        c.initialize();
        c.setCounterFunction(CtrController::PulseTrain);
        cycle(c, [&c] { return c.isRunning() && !c.isBusy(); });
    }

    void dio()
    {
        DioController c;
        c.initialize();
        c.setPattern(DioController::Ramp);
        c.setStepInterval(5);
        cycle(c, [&c] { return c.hasWritten(); });
    }

    void gen()
    {
        GenController c;
        c.initialize();
        cycle(c, [&c] { return c.channel0()->generating(); });
    }

#ifdef MYBENCH_STABILITY_POWER
    // The Power Profiler runs on the simulated PPK2 (LmbHub), not on the myDAQ: pull it mid-run,
    // check the loss is reported, select it again and run again.
    void power()
    {
        LmbHub::instance()->select(u"sim:ppk2"_s);
        QTRY_VERIFY_WITH_TIMEOUT(LmbHub::instance()->isConnected(), 5000);
        PowerController c;
        c.initialize();
        QVERIFY(c.deviceReady());
        c.setDutPower(true);
        c.run();
        QTRY_VERIFY_WITH_TIMEOUT(c.samplesMoved() > 20000, 10000);
        LmbHub::instance()->device()->simControl()->disconnect();
        QTRY_VERIFY_WITH_TIMEOUT(c.isIdle(), 8000);
        QVERIFY(c.hasError() || c.interruptedByDisconnect());
        c.stop();
        QVERIFY(c.isIdle());
        // Plug back: the hub lists the simulator again once it is selected afresh.
        LmbHub::instance()->select({});
        LmbHub::instance()->select(u"sim:ppk2"_s);
        QTRY_VERIFY_WITH_TIMEOUT(LmbHub::instance()->isConnected(), 8000);
        QTRY_VERIFY_WITH_TIMEOUT(c.deviceReady(), 5000);
        c.clearError();
        c.setDutPower(true);
        c.run();
        QTRY_VERIFY_WITH_TIMEOUT(c.isRunning(), 5000);
        const qint64 before = c.samplesMoved();
        QTRY_VERIFY_WITH_TIMEOUT(c.samplesMoved() > before + 20000, 10000);
        QVERIFY2(!c.hasError(), qPrintable(c.errorText()));
        c.stop();
        QTRY_VERIFY_WITH_TIMEOUT(c.isIdle(), 5000);
    }

    // Two devices at once (myDAQ simulator + sim:ppk2): pulling one stops only the instruments on it.
    void unplugOneOfTwoDevices()
    {
        LmbHub::instance()->select(u"sim:ppk2"_s);
        QTRY_VERIFY_WITH_TIMEOUT(LmbHub::instance()->isConnected(), 5000);
        ScopeController scope;
        scope.initialize();
        scope.setTriggerType(ScopeController::Immediate);
        PowerController power;
        power.initialize();
        QVERIFY(power.deviceReady());
        power.setDutPower(true);
        scope.run();
        power.run();
        QTRY_VERIFY_WITH_TIMEOUT(scope.acquisitionCount() > 2 && power.samplesMoved() > 20000, 10000);

        // The myDAQ goes: the scope stops and says so, the profiler does not notice.
        unplug();
        checkLoss(scope);
        QVERIFY(power.isRunning() && !power.hasError());
        const qint64 moved = power.samplesMoved();
        QTRY_VERIFY_WITH_TIMEOUT(power.samplesMoved() > moved + 20000, 5000);
        plug();
        scope.clearError();
        scope.run();
        QTRY_VERIFY_WITH_TIMEOUT(scope.isRunning() && scope.acquisitionCount() > 0, 5000);

        // Now the profiler goes: it stops, the scope runs on.
        LmbHub::instance()->device()->simControl()->disconnect();
        QTRY_VERIFY_WITH_TIMEOUT(power.isIdle(), 8000);
        QVERIFY(power.hasError() || power.interruptedByDisconnect());
        QVERIFY(scope.isRunning() && !scope.hasError());
        const int frames = scope.acquisitionCount();
        QTRY_VERIFY_WITH_TIMEOUT(scope.acquisitionCount() > frames + 2, 5000);
        scope.stop();
        QTRY_VERIFY_WITH_TIMEOUT(scope.isIdle(), 5000);
        LmbHub::instance()->select({});
        LmbHub::instance()->select(u"sim:ppk2"_s);
        QTRY_VERIFY_WITH_TIMEOUT(LmbHub::instance()->isConnected(), 8000);
    }
#endif

    // Everything that can share the device runs at once; one unplug stops them all.
    void severalInstrumentsAtOnce()
    {
        QTemporaryDir dir;
        ScopeController scope;
        scope.initialize();
        scope.setTriggerType(ScopeController::Immediate);
        GenController gen;
        gen.initialize();
        DmmController dmm;
        dmm.initialize();
        CtrController ctr;
        ctr.initialize();
        DioController dio;
        dio.initialize();
        dio.setPattern(DioController::Ramp);
        dio.setStepInterval(5);
        dio.setInputMask(0);
        dio.setOutputMask(0xF0);   // DIO 1 stays free for the counter
        InstrumentController* all[] = {&scope, &gen, &dmm, &ctr, &dio};

        for (int round = 0; round < 2; ++round) {
            for (auto* c : all)
                c->clearError();
            for (auto* c : all)
                c->run();
            QTRY_VERIFY_WITH_TIMEOUT(scope.hasRecord() && gen.channel0()->generating() && dmm.acquisitionCount() > 1
                                         && ctr.acquisitionCount() > 1 && dio.hasWritten(), 10000);
            for (auto* c : all)
                QVERIFY2(c->isRunning() && !c->isPaused(), qPrintable(c->title() + u" " + c->pauseReason()));
            QTest::qWait(200);
            unplug();
            for (auto* c : all)
                checkLoss(*c);
            if (QTest::currentTestFailed())
                return;
            plug();
        }
        // After the second replug the scope runs again.
        for (auto* c : all)
            c->clearError();
        scope.run();
        QTRY_VERIFY_WITH_TIMEOUT(scope.isRunning() && scope.acquisitionCount() > 0, 10000);
        scope.stop();
        QTRY_VERIFY_WITH_TIMEOUT(scope.isIdle(), 5000);
        QVERIFY2(!scope.hasError(), qPrintable(scope.errorText()));
    }

    // Destroying controllers after the unplug (the application closing with the device gone).
    void destroyAfterUnplug()
    {
        auto scope = std::make_unique<ScopeController>();
        scope->initialize();
        auto gen = std::make_unique<GenController>();
        gen->initialize();
        scope->run();
        gen->run();
        QTRY_VERIFY_WITH_TIMEOUT(scope->hasRecord() && gen->channel0()->generating(), 10000);
        unplug();
        scope.reset();
        gen.reset();
        plug();
    }
};

QTEST_GUILESS_MAIN(TestUnplug)
#include "tst_unplug.moc"
