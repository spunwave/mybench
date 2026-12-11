// PowerController against the simulated PPK2 (sim:ppk2): a run with a known load, an injected gap,
// the supply controls and their limits, the window statistics, and a disconnect.
#include "powercontroller.h"

#include <mybench/lmbhub.h>

#include <libmybench/device.h>

#include <QFileInfo>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QElapsedTimer>
#include <QTest>

#include <cmath>
#include <functional>

using namespace Qt::StringLiterals;
using mybench::LmbHub;
using mybench::instruments::PowerController;

class TestPowerController : public QObject
{
    Q_OBJECT

    std::unique_ptr<PowerController> m_ctl;

    QTemporaryDir m_settingsDir;

    static bench::lmb::SimControl* sim()
    {
        const auto dev = LmbHub::instance()->device();
        return dev ? dev->simControl() : nullptr;
    }

    // Runs until `seconds` of record exist (the stream is paced in real time), then stops.
    // The load of the simulated DUT; its current only flows with the DUT connected.
    void setLoad(double amps)
    {
        QVERIFY(sim());
        sim()->setLoad(amps);
        m_ctl->setDutPower(true);
        QVERIFY(m_ctl->dutPower());
    }

    void runFor(double seconds, std::function<void()> midway = {})
    {
        m_ctl->run();
        QTRY_VERIFY_WITH_TIMEOUT(m_ctl->state() == mybench::InstrumentController::Running, 5000);
        bool done = false;
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < 10000 && !done) {
            QTest::qWait(20);
            if (midway && m_ctl->runStats().duration() >= seconds / 2) {
                midway();
                midway = {};
            }
            done = m_ctl->runStats().duration() >= seconds;
        }
        QVERIFY(done);
        m_ctl->stop();
        QTRY_VERIFY_WITH_TIMEOUT(m_ctl->isIdle(), 5000);
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);   // the choice of device is persisted
        // Settings in a folder of their own, as INI: on Windows the default (the registry,
        // without an organization name) cannot be written.
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
        QCoreApplication::setOrganizationName(u"MYBENCH-test"_s);
        mybench::InstrumentController::setRestoreSavedSettings(false);
        LmbHub::instance()->select(u"sim:ppk2"_s);
        QTRY_VERIFY_WITH_TIMEOUT(LmbHub::instance()->isConnected(), 5000);
    }

    void init()
    {
        LmbHub::instance()->select(u"sim:ppk2"_s);
        QTRY_VERIFY_WITH_TIMEOUT(LmbHub::instance()->isConnected(), 5000);
        m_ctl = std::make_unique<PowerController>();
        m_ctl->initialize();
        QVERIFY(m_ctl->deviceReady());
        QVERIFY(m_ctl->canRun());
    }

    void cleanup() { m_ctl.reset(); }

    void deviceFacetsAreReported()
    {
        QVERIFY(m_ctl->hasSupply());
        QVERIFY(m_ctl->hasSource());
        QVERIFY(m_ctl->hasLogic());
        QVERIFY(m_ctl->voltageMinimum() > 0 && m_ctl->voltageMaximum() > m_ctl->voltageMinimum());
        QVERIFY(m_ctl->deviceName().length() > 0);
    }

    void halfSecondRunMeasuresTheLoad()
    {
        setLoad(0.002);
        runFor(0.5);
        QVERIFY(m_ctl->runStats().duration() >= 0.5);
        QVERIFY2(std::abs(m_ctl->meanCurrent() - 0.002) < 0.002 * 0.01, qPrintable(QString::number(m_ctl->meanCurrent())));
        QVERIFY(std::abs(m_ctl->minCurrent() - 0.002) < 0.002 * 0.05);
        QVERIFY(std::abs(m_ctl->maxCurrent() - 0.002) < 0.002 * 0.05);
        QCOMPARE(m_ctl->gapCount(), 0);
        QCOMPARE(m_ctl->lostSamples(), qulonglong(0));
        // charge = mean current x time of the valid samples; energy at the set voltage
        QVERIFY(std::abs(m_ctl->charge() - 0.002 * m_ctl->duration()) < 0.002 * m_ctl->duration() * 0.01);
        QVERIFY(std::abs(m_ctl->energy() - m_ctl->charge() * m_ctl->voltage()) < 1e-12);
        QVERIFY(m_ctl->hasData());
        QVERIFY(m_ctl->current()->count() >= 50000);
        QVERIFY(m_ctl->logic()->endX() > 0.4);
    }

    void aLostBlockIsAGapNotInterpolated()
    {
        setLoad(0.001);
        runFor(0.6, [this] { sim()->drop(650); });
        QVERIFY(m_ctl->gapCount() >= 1);
        QVERIFY(m_ctl->lostSamples() > 0);
        // The trace holds NaN where the samples are missing.
        const auto trace = m_ctl->current()->snapshot();
        size_t gaps = 0;
        for (size_t i = 0; i < trace->size(); ++i)
            gaps += std::isnan(trace->yAt(i)) ? 1 : 0;
        QCOMPARE(qulonglong(gaps), m_ctl->lostSamples());
        // The mean is that of the valid samples: the gap neither lowers it nor adds charge.
        QVERIFY(std::abs(m_ctl->meanCurrent() - 0.001) < 0.001 * 0.01);
    }

    void windowStatisticsFollowTheSelection()
    {
        setLoad(0.004);
        runFor(0.4);
        m_ctl->setStatsBasis(1);
        QVERIFY(m_ctl->selectionTo() > m_ctl->selectionFrom());
        QTRY_VERIFY(!std::isnan(m_ctl->meanCurrent()));
        m_ctl->setSelection(0.1, 0.3);
        QTRY_VERIFY_WITH_TIMEOUT(std::abs(m_ctl->duration() - 0.2) < 0.001, 2000);
        QVERIFY(std::abs(m_ctl->meanCurrent() - 0.004) < 0.004 * 0.01);
        m_ctl->setStatsBasis(0);
        QVERIFY(m_ctl->duration() >= 0.4);
    }

    void captureRoundTripsThroughAPpk2File()
    {
        setLoad(0.002);
        runFor(0.3);
        const double mean = m_ctl->meanCurrent();
        const double duration = m_ctl->duration();
        const auto before = m_ctl->current()->snapshot();
        QVERIFY(before && !before->empty());
        QTemporaryDir dir;
        const QUrl file = QUrl::fromLocalFile(dir.filePath(u"capture.ppk2"_s));
        QVERIFY2(m_ctl->saveCapture(file), qPrintable(m_ctl->lastFileError()));
        QVERIFY(QFileInfo::exists(file.toLocalFile()));

        // A fresh controller (no device needed) shows it offline.
        PowerController other;
        QVERIFY2(other.openCapture(file), qPrintable(other.lastFileError()));
        const auto after = other.current()->snapshot();
        QVERIFY(after);
        QCOMPARE(after->size(), before->size());
        QVERIFY(other.hasData());
        QVERIFY(std::abs(other.meanCurrent() - mean) < std::abs(mean) * 1e-4);
        QVERIFY(std::abs(other.duration() - duration) < 1e-6);
        for (size_t i = 0; i < before->size(); i += 97) {
            const double a = before->yAt(i), b = after->yAt(i);
            QVERIFY(std::isnan(a) ? std::isnan(b) : std::abs(a - b) <= std::abs(a) * 1e-6 + 1e-12);
        }
        // Not a capture: refused with a sentence.
        QFile bad(dir.filePath(u"bad.ppk2"_s));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("not a zip");
        bad.close();
        QVERIFY(!other.openCapture(QUrl::fromLocalFile(bad.fileName())));
        QVERIFY(!other.lastFileError().isEmpty());
        QVERIFY(other.hasData());   // the record on screen is kept
    }

    void dutPowerConfirmationIsRemembered()
    {
        QSettings().remove(u"power/dutPowerConfirmed"_s);
        QVERIFY(!m_ctl->dutPowerConfirmed());
        QSignalSpy spy(m_ctl.get(), &PowerController::dutPowerConfirmedChanged);
        m_ctl->confirmDutPower();
        QVERIFY(m_ctl->dutPowerConfirmed());
        QCOMPARE(spy.count(), 1);
        m_ctl->confirmDutPower();
        QCOMPARE(spy.count(), 1);
        PowerController again;
        QVERIFY(again.dutPowerConfirmed());
    }

    void supplyHonoursTheDeviceLimits()
    {
        m_ctl->setSupplyMode(PowerController::Source);
        m_ctl->setVoltage(100.0);
        QCOMPARE(m_ctl->voltage(), m_ctl->voltageMaximum());
        QVERIFY(!m_ctl->inputWarning().isEmpty());
        m_ctl->setVoltage(0.1);
        QCOMPARE(m_ctl->voltage(), m_ctl->voltageMinimum());
        m_ctl->setVoltage(3.0);
        // The supply of the device follows (mode and voltage are applied while idle).
        auto* supply = LmbHub::instance()->device()->powerSupply();
        QCOMPARE(supply->state().mode, bench::lmb::SupplyMode::Internal);
        QCOMPARE(supply->state().volts, 3.0);
    }

    void dutPowerSwitchesAndReleases()
    {
        m_ctl->setSupplyMode(PowerController::Source);
        m_ctl->setVoltage(3.3);
        auto* supply = LmbHub::instance()->device()->powerSupply();
        m_ctl->setDutPower(true);
        QVERIFY(m_ctl->dutPower());
        QVERIFY(m_ctl->holdsOutputs());
        QVERIFY(supply->state().outputOn);
        // Changing the mode first disconnects the DUT.
        m_ctl->setSupplyMode(PowerController::Ammeter);
        QVERIFY(!m_ctl->dutPower());
        QVERIFY(!supply->state().outputOn);
        m_ctl->setDutPower(true);
        QVERIFY(supply->state().outputOn);
        m_ctl->returnToSafeState();   // what Stop / closing the panel do for a powered DUT
        QTRY_VERIFY(!supply->state().outputOn);
        QVERIFY(!m_ctl->holdsOutputs());
    }

    void disconnectStopsTheRunAndSaysSo()
    {
        setLoad(0.001);
        m_ctl->run();
        QTRY_VERIFY_WITH_TIMEOUT(m_ctl->state() == mybench::InstrumentController::Running, 5000);
        QTest::qWait(100);
        sim()->disconnect();
        QTRY_VERIFY_WITH_TIMEOUT(m_ctl->isIdle(), 5000);
        QVERIFY(m_ctl->hasError() || m_ctl->interruptedByDisconnect());
    }

    void withoutADeviceItRefusesToRun()
    {
        LmbHub::instance()->select({});
        QTRY_VERIFY(!m_ctl->deviceReady());
        QVERIFY(!m_ctl->canRun());
        m_ctl->run();
        QVERIFY(m_ctl->isIdle());
    }
};

QTEST_MAIN(TestPowerController)
#include "tst_powercontroller.moc"
