// Free-flow capture (docs/help/log.md): the capture file (write, read, damaged, converters) and
// the Data Logger at free-flow rates against the simulator: a gap-free stream at the device's
// maximum rate, an injected gap that is shown, a bounded chart window over a long run, the
// limits that refuse a setup, and the file round trip (open, scroll, convert).
#include "freeflowfile.h"
#include "logcontroller.h"

#include <mybench/devicehub.h>
#include <mybench/instrumentregistry.h>

#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include <cmath>

using namespace mybench;
using namespace mybench::instruments;
using namespace Qt::StringLiterals;

namespace {

int countNaN(const plot::TraceSnapshot& s)
{
    int n = 0;
    for (size_t i = 0; i < s->size(); ++i)
        n += std::isnan(s->yAt(i)) ? 1 : 0;
    return n;
}

QByteArray readAll(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

}  // namespace

class TstFreeFlow : public QObject
{
    Q_OBJECT

    // Records a capture file at `rate` for `seconds` (a set time) and waits for the run to end.
    static QString capture(LogController& ctl, const QString& folder, double rate, double seconds, bool two = true)
    {
        ctl.setFolder(folder);
        ctl.setFileType(LogController::CaptureFile);
        ctl.setSamplingRate(rate);
        ctl.setAi1Enabled(two);
        ctl.setStopAfterEnabled(true);
        ctl.setStopAfterMinutes(seconds / 60.0);
        ctl.startRecording();
        return {};
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        InstrumentController::setRestoreSavedSettings(false);
        registerLog(*InstrumentRegistry::instance());
        DeviceHub::instance()->select(u"sim:0"_s);
        QVERIFY(DeviceHub::instance()->isConnected());
    }

    // --- the file ----------------------------------------------------------------------------

    void fileRoundTripGapsAndDamage()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"a.mbcap"_s);
        logger::CaptureHeader h;
        h.channels = {u"AI 0"_s, u"AI 1"_s};
        h.rate = 1000;
        h.range = 10;
        h.startEpoch = 1700000000.5;
        h.software = u"MYBENCH test"_s;
        {
            logger::CaptureWriter w;
            QString error;
            QVERIFY2(w.open(path, h, &error), qPrintable(error));
            logger::CaptureWriter other;
            QVERIFY(!other.open(path, h, &error));   // never overwrites
            std::vector<std::vector<double>> block(2, std::vector<double>(100));
            for (int i = 0; i < 100; ++i) {
                block[0][size_t(i)] = i * 0.01;
                block[1][size_t(i)] = -i * 0.02;
            }
            QVERIFY(w.writeFrames(block, 0));
            w.writeGap(100, 50);
            QVERIFY(w.writeFrames(block, 150));
            QVERIFY(w.flush());
            QCOMPARE(w.frames(), 200);
        }
        logger::CaptureReader r;
        QVERIFY(r.open(path));
        QCOMPARE(r.header().channels, h.channels);
        QCOMPARE(r.header().rate, 1000.0);
        QCOMPARE(r.header().range, 10.0);
        QCOMPARE(r.header().startEpoch, 1700000000.5);
        QCOMPARE(r.frames(), 250);
        QCOMPARE(r.lostFrames(), 50);
        QCOMPARE(int(r.gaps().size()), 1);
        QCOMPARE(r.gaps()[0].firstFrame, 100);
        QVERIFY(!r.truncated());
        const auto data = r.read(95, 60);   // across the gap
        QCOMPARE(int(data[0].size()), 60);
        QVERIFY(qFuzzyCompare(data[0][0], 0.95f));
        QVERIFY(qFuzzyCompare(data[1][4], -1.98f));   // frame 99
        QVERIFY(std::isnan(data[0][5]));
        QVERIFY(std::isnan(data[0][54]));
        QCOMPARE(data[0][55], 0.0f);   // frame 150: the second block starts again
        QVERIFY(qFuzzyCompare(data[0][56], 0.01f));

        // A file cut off inside a block is read up to the last whole block.
        QByteArray bytes = readAll(path);
        const QString cut = dir.filePath(u"cut.mbcap"_s);
        QFile out(cut);
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write(bytes.left(bytes.size() - 37));
        out.close();
        logger::CaptureReader c;
        QVERIFY(c.open(cut));
        QVERIFY(c.truncated());
        QCOMPARE(c.frames(), 100 + 50);   // the second block is lost, the gap record stays
        QCOMPARE(int(c.gaps().size()), 1);

        // A jump nobody announced is a gap too.
        const QString jump = dir.filePath(u"jump.mbcap"_s);
        {
            logger::CaptureWriter w;
            QVERIFY(w.open(jump, h));
            std::vector<std::vector<double>> block(2, std::vector<double>(10, 1.0));
            w.writeFrames(block, 0);
            w.writeFrames(block, 30);
        }
        logger::CaptureReader j;
        QVERIFY(j.open(jump));
        QCOMPARE(j.lostFrames(), 20);

        // Not a capture file.
        const QString junk = dir.filePath(u"junk.mbcap"_s);
        QFile f(junk);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("hello\n");
        f.close();
        QString error;
        QVERIFY(!logger::CaptureReader().open(junk, &error));
        QVERIFY(!error.isEmpty());
    }

    void convertersStreamAndMarkGaps()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"a.mbcap"_s);
        logger::CaptureHeader h;
        h.channels = {u"AI 0"_s};
        h.rate = 1000;
        h.range = 10;
        h.software = u"MYBENCH test"_s;
        {
            logger::CaptureWriter w;
            QVERIFY(w.open(path, h));
            std::vector<std::vector<double>> block(1, std::vector<double>(100, 5.0));
            w.writeFrames(block, 0);
            w.writeGap(100, 20);
            w.writeFrames(block, 120);
        }
        QString error;
        const QString csv = dir.filePath(u"a.csv"_s);
        QVERIFY2(logger::exportCsv(path, csv, ',', 0, -1, &error), qPrintable(error));
        const QList<QByteArray> lines = readAll(csv).split('\n');
        int rows = 0;
        bool gapLine = false;
        for (const QByteArray& line : lines) {
            gapLine |= line.startsWith("# GAP:") && line.contains("20 samples lost");
            rows += (!line.isEmpty() && !line.startsWith('#') && !line.startsWith("Time")) ? 1 : 0;
        }
        QVERIFY(gapLine);
        QCOMPARE(rows, 200);   // the gap's 20 frames are not invented
        QVERIFY(readAll(csv).contains("\nTime (s),AI 0 (V)\n"));
        QVERIFY(readAll(csv).contains("0.12,5\n"));   // the time column jumps over the gap
        QVERIFY(!logger::exportCsv(path, csv, ',', 0, -1, &error));   // never overwrites

        const QString wav = dir.filePath(u"a.wav"_s);
        QVERIFY2(logger::exportWav(path, wav, 0, -1, &error), qPrintable(error));
        const QByteArray w = readAll(wav);
        QCOMPARE(w.size(), 44 + 220 * 2);   // gap frames are silence
        QCOMPARE(w.left(4), QByteArray("RIFF"));
        QCOMPARE(qFromLittleEndian<quint32>(w.constData() + 24), quint32(1000));
        QCOMPARE(qFromLittleEndian<qint16>(w.constData() + 44), qint16(16384));   // 5 V of 10 V
        QCOMPARE(qFromLittleEndian<qint16>(w.constData() + 44 + 105 * 2), qint16(0));
    }

    // --- the instrument ----------------------------------------------------------------------

    // The simulated myDAQ's limit is 200 kS/s per channel: both channels at that rate for a set
    // time arrive whole, in the chart and in the file, without a gap.
    void gapFreeAtMaximumRate()
    {
        QTemporaryDir dir;
        LogController ctl;
        ctl.initialize();
        ctl.setSamplingRate(1e9);
        QCOMPARE(ctl.samplingRate(), 200000.0);   // the limit is the device's
        QVERIFY(ctl.freeFlow());
        capture(ctl, dir.path(), 200000, 3.0);
        QVERIFY(ctl.problemText().isEmpty());
        QVERIFY(ctl.budgetText().contains(u"2 × 200 kS/s"_s));
        QTRY_VERIFY_WITH_TIMEOUT(ctl.recording(), 3000);
        const QString path = ctl.recordFile();
        QVERIFY(path.endsWith(u".mbcap"_s));
        QTRY_VERIFY_WITH_TIMEOUT(ctl.isIdle(), 15000);   // the set time ended the run
        QCOMPARE(ctl.gapCount(), 0);
        QCOMPARE(ctl.lostSamples(), 0.0);
        QCOMPARE(int(ctl.ai0()->count()), 600000);   // exactly 3 s
        QCOMPARE(int(ctl.ai1()->count()), 600000);

        logger::CaptureReader r;
        QVERIFY(r.open(path));
        QCOMPARE(r.frames(), 600000);
        QVERIFY(r.gaps().empty());
        QVERIFY(!r.truncated());
        QCOMPARE(r.header().rate, 200000.0);
        const auto file = r.read(0, 600000);
        const auto chart = ctl.ai0()->snapshot();
        const auto chart1 = ctl.ai1()->snapshot();
        QCOMPARE(int(chart->size()), 600000);
        for (size_t i = 0; i < 600000; i += 997) {
            QVERIFY(std::abs(double(file[0][i]) - chart->yAt(i)) < 1e-5);
            QVERIFY(std::abs(double(file[1][i]) - chart1->yAt(i)) < 1e-5);
        }
        QCOMPARE(countNaN(chart), 0);
    }

    // The worker stalls, the device buffer (0.2 s here) overflows: the lost time is a gap in the
    // chart (a break), in the file (a record) and in the counters.
    void injectedGapIsShown()
    {
        QTemporaryDir dir;
        LogController ctl;
        ctl.initialize();
        ctl.setBufferSeconds(0.2);
        ctl.setFolder(dir.path());
        ctl.setFileType(LogController::CaptureFile);
        ctl.setSamplingRate(5000);
        ctl.startRecording();
        QTRY_VERIFY_WITH_TIMEOUT(ctl.recording(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(ctl.recordRows() >= 1000, 5000);
        QCOMPARE(ctl.gapCount(), 0);
        ctl.stallWorker(1.5);   // the simulated device keeps at least 1 s
        QTRY_VERIFY_WITH_TIMEOUT(ctl.gapCount() >= 1, 6000);
        QVERIFY(ctl.lostSamples() >= 5000);   // about 1.5 s of 5 kS/s
        QVERIFY(ctl.lostSamples() < 10000);
        QVERIFY(ctl.lostSeconds() > 1.0);
        QCOMPARE(ctl.gaps().size(), qsizetype(ctl.gapCount()));
        const QVariantMap gap = ctl.gaps().first().toMap();
        QVERIFY(gap[u"seconds"_s].toDouble() > 1.0);
        QTRY_VERIFY_WITH_TIMEOUT(ctl.recordRows() >= 3000, 8000);   // and it streams on after the gap
        const QString path = ctl.recordFile();
        ctl.stop();
        QTRY_VERIFY_WITH_TIMEOUT(ctl.isIdle(), 5000);

        // Shown: a run of NaN of the lost length, so the plot breaks there.
        const auto chart = ctl.ai0()->snapshot();
        QCOMPARE(double(countNaN(chart)), ctl.lostSamples());
        // Kept: the file says where and how much, and the frame numbers go on after it.
        logger::CaptureReader r;
        QVERIFY(r.open(path));
        QCOMPARE(int(r.gaps().size()), ctl.gapCount());
        QCOMPARE(double(r.lostFrames()), ctl.lostSamples());
        QCOMPARE(int64_t(chart->size()), r.frames());   // chart and file agree on the timeline
        QVERIFY(std::isnan(r.read(r.gaps()[0].firstFrame, 1)[0][0]));
    }

    // Memory does not grow with the run: the chart keeps a window, the file keeps everything.
    void chartWindowIsBounded()
    {
        QTemporaryDir dir;
        LogController ctl;
        ctl.initialize();
        ctl.setChartSamples(70000);
        capture(ctl, dir.path(), 100000, 2.5, false);   // 250000 samples against a window of 70000
        QTRY_VERIFY_WITH_TIMEOUT(ctl.recording(), 3000);
        const QString path = ctl.recordFile();
        qsizetype peak = 0;
        QElapsedTimer timer;
        timer.start();
        while (!ctl.isIdle() && timer.elapsed() < 15000) {
            peak = std::max(peak, qsizetype(ctl.ai0()->count()));
            QTest::qWait(20);
        }
        QVERIFY(ctl.isIdle());
        peak = std::max(peak, qsizetype(ctl.ai0()->count()));
        QVERIFY2(peak <= 70000 + 65536, qPrintable(QString::number(peak)));   // window + one chunk
        QVERIFY(peak >= 70000);
        QCOMPARE(ctl.gapCount(), 0);
        logger::CaptureReader r;
        QVERIFY(r.open(path));
        QCOMPARE(r.frames(), 250000);   // nothing is lost to the window
        // The newest samples are the ones the chart keeps.
        const auto chart = ctl.ai0()->snapshot();
        const auto tail = r.read(r.frames() - 100, 100);
        for (size_t i = 0; i < 100; ++i)
            QVERIFY(std::abs(double(tail[0][i]) - chart->yAt(chart->size() - 100 + i)) < 1e-5);
    }

    void limitsRefuseOrWarn()
    {
        QTemporaryDir dir;
        LogController ctl;
        ctl.initialize();
        ctl.setFolder(dir.path());
        QVERIFY(!ctl.freeFlow());
        QVERIFY(ctl.problemText().isEmpty());
        ctl.setSamplingRate(50000);
        QVERIFY(ctl.freeFlow());
        // A text file cannot follow 50 kS/s: refused with the way out, nothing starts.
        QVERIFY(ctl.problemText().contains(u"Capture format"_s));
        ctl.startRecording();
        QVERIFY(!ctl.isRunning());
        QVERIFY(!ctl.recordPending());
        QVERIFY(ctl.fileBytesPerSecond() > 1e6);
        ctl.setFileType(LogController::CaptureFile);
        QVERIFY(ctl.problemText().isEmpty());
        QCOMPARE(ctl.fileBytesPerSecond(), 4.0 * 50000);
        ctl.setAi1Enabled(true);
        QCOMPARE(ctl.fileBytesPerSecond(), 8.0 * 50000);
        QVERIFY(ctl.budgetText().contains(u"USB about 200 kB/s"_s) || ctl.budgetText().contains(u"USB about 200"_s));
        // The DMM shares the loop.
        ctl.setDmmEnabled(true);
        QVERIFY(ctl.problemText().contains(u"DMM"_s));
        ctl.run();
        QVERIFY(!ctl.isRunning());
        ctl.setDmmEnabled(false);
        QVERIFY(ctl.problemText().isEmpty());
        // Text files are fine up to their limit.
        ctl.setFileType(LogController::CsvFile);
        ctl.setSamplingRate(10000);
        QVERIFY(ctl.problemText().isEmpty());
        // The window length of the chart is in the budget.
        QVERIFY(ctl.budgetText().contains(u"Chart keeps the last"_s));
    }

    // The text formats are allowed up to 10 kS/s per channel: both channels, two seconds, every
    // row in the file and no gap.
    void textFileKeepsUpAtItsLimit()
    {
        QTemporaryDir dir;
        LogController ctl;
        ctl.initialize();
        ctl.setFolder(dir.path());
        ctl.setFileType(LogController::CsvFile);
        ctl.setSamplingRate(10000);
        ctl.setAi1Enabled(true);
        ctl.setStopAfterEnabled(true);
        ctl.setStopAfterMinutes(2.0 / 60.0);
        ctl.startRecording();
        QTRY_VERIFY_WITH_TIMEOUT(ctl.recording(), 3000);
        const QString path = ctl.recordFile();
        QTRY_VERIFY_WITH_TIMEOUT(ctl.isIdle(), 15000);
        QCOMPARE(ctl.gapCount(), 0);
        const QByteArray text = readAll(path);
        int rows = 0;
        for (const QByteArray& line : text.split('\n'))
            rows += (!line.isEmpty() && !line.startsWith('#') && !line.startsWith("Time")) ? 1 : 0;
        QCOMPARE(rows, 20000);
    }

    // A set time ends the run on the exact sample, also without a file.
    void setTimeEndsOnTheSample()
    {
        LogController ctl;
        ctl.initialize();
        ctl.setSamplingRate(20000);
        ctl.setStopAfterEnabled(true);
        ctl.setStopAfterMinutes(0.5 / 60.0);
        ctl.run();
        QTRY_VERIFY_WITH_TIMEOUT(ctl.isRunning(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(ctl.isIdle(), 8000);
        QCOMPARE(int(ctl.ai0()->count()), 10000);
    }

    // Open, scroll back, convert: a capture longer than the chart window is shown from any
    // second, a gap in it is marked, and the converters stream the whole file.
    void openScrollConvert()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"long.mbcap"_s);
        logger::CaptureHeader h;
        h.channels = {u"AI 1"_s};
        h.rate = 10000;
        h.range = 2;
        h.startEpoch = 1700000000;
        h.software = u"MYBENCH test"_s;
        {
            logger::CaptureWriter w;
            QVERIFY(w.open(path, h));
            for (int block = 0; block < 6; ++block) {   // 6 s, a ramp in frame numbers
                if (block == 3)
                    w.writeGap(30000, 5000);
                std::vector<std::vector<double>> data(1, std::vector<double>(10000));
                const int64_t first = block * 10000 + (block >= 3 ? 5000 : 0);
                for (int i = 0; i < 10000; ++i)
                    data[0][size_t(i)] = double((first + i) % 1000) / 1000.0;
                w.writeFrames(data, first);
            }
        }
        LogController ctl;
        ctl.initialize();
        ctl.setChartSamples(20000);   // two seconds of the file
        QCOMPARE(ctl.openRecording(QUrl::fromLocalFile(path), 0), QString());
        QVERIFY(!ctl.ai0Enabled());
        QVERIFY(ctl.ai1Enabled());
        QCOMPARE(ctl.samplingRate(), 10000.0);
        QCOMPARE(int(ctl.ai1()->count()), 20000);
        QCOMPARE(ctl.openedDuration(), 6.5);
        QCOMPARE(ctl.openedStart(), 0.0);
        QCOMPARE(ctl.gapCount(), 1);
        QCOMPARE(ctl.gaps().size(), 0);   // the gap (3.0 s) is outside this window; the file's count says it exists
        QVERIFY(qFuzzyCompare(ctl.openedLostSeconds(), 0.5));
        // Scroll: from 2.5 s the window holds the gap.
        QCOMPARE(ctl.openRecording(QUrl::fromLocalFile(path), 2.5), QString());
        QCOMPARE(ctl.gaps().size(), 1);
        const auto s = ctl.ai1()->snapshot();
        QCOMPARE(countNaN(s), 5000);
        QCOMPARE(ctl.openedStart(), 2.5);
        QVERIFY(std::abs(s->xAt(0) - 1700002.5 * 0 - (1700000000 + 2.5)) < 1e-6);
        QVERIFY(qFuzzyCompare(s->yAt(0), 0.0));   // frame 25000 % 1000 == 0
        // Convert all of it, and a part.
        QCOMPARE(ctl.convertRecording({}, QUrl::fromLocalFile(dir.filePath(u"all.csv"_s)), u"csv"_s), QString());
        QCOMPARE(readAll(dir.filePath(u"all.csv"_s)).count('\n') >= 60000 + 1, true);
        QCOMPARE(ctl.convertRecording({}, QUrl::fromLocalFile(dir.filePath(u"part.wav"_s)), u"wav"_s, 1.0, 0.5), QString());
        QCOMPARE(readAll(dir.filePath(u"part.wav"_s)).size(), 44 + 5000 * 2);
        QVERIFY(!ctl.convertRecording({}, QUrl::fromLocalFile(dir.filePath(u"part.wav"_s)), u"wav"_s).isEmpty());   // exists
        QVERIFY(!ctl.openRecording(QUrl::fromLocalFile(dir.filePath(u"nothing.mbcap"_s))).isEmpty());
    }
};

QTEST_MAIN(TstFreeFlow)
#include "tst_freeflow.moc"
