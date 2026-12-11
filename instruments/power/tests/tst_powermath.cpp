// Power Profiler statistics: run accumulation, windows of a recorded trace, gaps.
#include "powermath.h"

#include <mybench/plot/tracebuffer.h>

#include <QTest>

#include <cmath>
#include <vector>

using namespace mybench::instruments;

class TestPowerMath : public QObject
{
    Q_OBJECT

private slots:
    void runStats()
    {
        CurrentStats s;
        s.dt = 1e-5;
        QVERIFY(std::isnan(s.mean()));
        QVERIFY(!s.hasData());
        for (int i = 0; i < 1000; ++i)
            s.addValid(i % 2 ? 1e-3 : 3e-3);
        QCOMPARE(s.samples, quint64(1000));
        QVERIFY(qFuzzyCompare(s.mean(), 2e-3));
        QCOMPARE(s.minimum, 1e-3);
        QCOMPARE(s.maximum, 3e-3);
        QVERIFY(qFuzzyCompare(s.charge(), 2e-3 * 1000 * 1e-5));   // 20 uC
        QVERIFY(qFuzzyCompare(s.energy(3.3), 20e-6 * 3.3));
        QVERIFY(qFuzzyCompare(s.duration(), 0.01));
    }

    void gapsCountAsTimeNotCharge()
    {
        CurrentStats s;
        s.dt = 1e-5;
        for (int i = 0; i < 100; ++i)
            s.addValid(1e-3);
        s.addGap(100);
        s.addGap(0);   // nothing
        for (int i = 0; i < 100; ++i)
            s.addValid(1e-3);
        QCOMPARE(s.gapCount, quint64(1));
        QCOMPARE(s.lostSamples, quint64(100));
        QVERIFY(qFuzzyCompare(s.mean(), 1e-3));   // not pulled down by the gap
        QVERIFY(qFuzzyCompare(s.charge(), 1e-3 * 200 * 1e-5));
        QVERIFY(qFuzzyCompare(s.duration(), 300 * 1e-5));
    }

    void windowOfATrace()
    {
        mybench::plot::TraceBuffer buffer;
        buffer.startUniform(0.0, 1e-3);
        std::vector<double> y(1000, 1e-3);
        for (int i = 400; i < 500; ++i)
            y[size_t(i)] = std::nan("");           // a gap of 100 ms
        for (int i = 500; i < 1000; ++i)
            y[size_t(i)] = 5e-3;
        buffer.appendSamples(std::span<const double>(y));
        const auto snapshot = buffer.snapshot();

        const CurrentStats first = windowStats(snapshot, 0.0, 0.4);
        QCOMPARE(first.samples, quint64(400));
        QVERIFY(qFuzzyCompare(first.mean(), 1e-3));
        QCOMPARE(first.gapCount, quint64(0));

        const CurrentStats across = windowStats(snapshot, 0.3, 0.6);
        QCOMPARE(across.lostSamples, quint64(100));
        QCOMPARE(across.gapCount, quint64(1));
        QCOMPARE(across.samples, quint64(200));
        QCOMPARE(across.minimum, 1e-3);
        QCOMPARE(across.maximum, 5e-3);
        QVERIFY(qFuzzyCompare(across.mean(), (100 * 1e-3 + 100 * 5e-3) / 200));

        QCOMPARE(windowStats(snapshot, 0.5, 0.5).samples, quint64(0));   // empty window
    }

    void texts()
    {
        QVERIFY(formatCharge(12.5e-6).contains(QStringLiteral("µC")));
        QVERIFY(formatCharge(7.2).contains(QStringLiteral("Ah")));   // 2 mAh
        QVERIFY(formatEnergy(3.3e-3).contains(QStringLiteral("mJ")));
        QCOMPARE(formatCharge(std::nan("")), QStringLiteral("—"));
    }
};

QTEST_GUILESS_MAIN(TestPowerMath)
#include "tst_powermath.moc"
