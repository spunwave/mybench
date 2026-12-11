// mybench_soak: runs instruments on the simulated myDAQ for a long time and watches them.
//
//   mybench_soak [--duration 30m] [--interval 30s] [--warmup 5m] [--window 20m] [--dir path]
//                [--json file] [--csv file] [--rss-pct 10] [--rss-mb 20] [--fd-slack 2] [--thread-slack 2]
//                [--stall 2s] [--min-rate 0.95] <profile>...
//   mybench_soak --list
//
// A profile is one instrument at its most demanding settings (scope, scope-hires, scope-roll, dmm, bode, dsa,
// dsa-octave, log, aeq, ctr, ctr-pulse, dio, gen), or "combo" (scope + generator + DMM together).
// Every interval it samples RSS, threads, open file descriptors, the event-loop latency and the
// instrument's frame and sample rates. It exits 1 when, after the warm-up: the resident memory
// grew by more than --rss-pct percent or --rss-mb MB over the window, file descriptors or threads
// grew, an instrument stopped by itself, produced nothing for more than --stall, or moved fewer
// samples than --min-rate of the nominal rate. A crash is a crash (non-zero exit by the signal).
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

#include <mydaq/sim_device.h>

#ifdef MYBENCH_STABILITY_POWER
#include "powercontroller.h"

#include <mybench/lmbhub.h>

#include <bench/lmb.h>
#endif

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numeric>
#include <vector>

#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

using namespace Qt::StringLiterals;
using namespace mybench;
using namespace mybench::instruments;

namespace {

// --- Process counters ------------------------------------------------------------------------

int statusValue(const char* key)
{
#ifdef Q_OS_LINUX
    QFile f(u"/proc/self/status"_s);
    if (f.open(QIODevice::ReadOnly)) {
        for (const QByteArray& line : f.readAll().split('\n'))
            if (line.startsWith(key))
                return line.mid(int(strlen(key)) + 1).trimmed().split(' ').first().toInt();
    }
#else
    Q_UNUSED(key)
#endif
    return 0;
}

// Resident memory plus what the kernel swapped out of the process: on a loaded machine RSS alone
// shrinks while the program keeps its memory, which would hide a leak.
double rssMb()
{
    return (statusValue("VmRSS:") + statusValue("VmSwap:")) / 1024.0;
}

int openFds()
{
#ifdef Q_OS_LINUX
    return int(QDir(u"/proc/self/fd"_s).entryList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::System).size());
#else
    return 0;
#endif
}

double parseSeconds(QString text)
{
    text = text.trimmed();
    double unit = 1;
    if (text.endsWith(u'h')) unit = 3600;
    else if (text.endsWith(u'm')) unit = 60;
    else if (text.endsWith(u's')) unit = 1;
    if (text.endsWith(u'h') || text.endsWith(u'm') || text.endsWith(u's'))
        text.chop(1);
    return text.toDouble() * unit;
}

// --- Subjects --------------------------------------------------------------------------------

struct Subject {
    QString name;
    std::unique_ptr<InstrumentController> controller;
    bool countsFrames = true;      // acquisitionCount moves; otherwise the sample throughput is the heartbeat
    bool stallCheck = true;
    double nominal = 0;            // samples/s, 0: only reported (filled in once running)
    bool restartWhenDone = false;  // the run ends by itself (a sweep): Run again, counted as normal operation
    int restarts = 0;
    double allowedGrowthMbPerHour = 0;   // a history buffer that is meant to fill (bounded, sized below)
    double minFps = 0;             // frames/s the instrument must reach (0: not checked)
    std::function<double()> nominalRate;   // evaluated 5 s after the start
    std::function<void(const QString& dir)> periodic;   // once per interval (exports, ...)
    // Live counters.
    int lastFrames = 0;
    qint64 lastProgress = 0;
    QElapsedTimer sinceProgress;
    double maxGapMs = 0;
    double rateSum = 0;
    int rateCount = 0;
    int framesAtMark = 0;
};

struct Profile {
    QStringList parts;
};

template <typename T>
T* make(Subject& s, const QString& name)
{
    auto c = std::make_unique<T>();
    c->initialize();
    T* raw = c.get();
    s.name = name;
    s.controller = std::move(c);
    return raw;
}

bool buildSubject(const QString& name, const QString& dir, Subject& s)
{
    if (name == u"scope"_s || name == u"scope-hires"_s) {
        // scope: 200 kS/s on both channels, edge trigger, the fastest display refresh.
        // scope-hires: the longest record (50 ms/div, high resolution: 100 001 samples a channel).
        auto* c = make<ScopeController>(s, name);
        const bool hires = name == u"scope-hires"_s;
        c->channel0()->setEnabled(true);
        c->channel1()->setEnabled(true);
        c->setTimePerDiv(hires ? 0.05 : 1e-3);
        c->setTriggerType(ScopeController::Edge);
        c->setSamplingMode(hires ? ScopeController::HighResolution : ScopeController::Standard);
        s.minFps = hires ? 0.5 : 15;   // between records the device is re-armed: the rate is the frame rate
        s.periodic = [c, name](const QString& d) { c->exportData(QUrl::fromLocalFile(d + u"/"_s + name + u".tsv"_s)); };
    } else if (name == u"scope-roll"_s) {
        auto* c = make<ScopeController>(s, name);
        c->channel0()->setEnabled(true);
        c->channel1()->setEnabled(true);
        c->setTimePerDiv(0.2);
        c->setRollMode(true);
        s.nominalRate = [c] { return c->sampleRate() * 2; };
        s.periodic = [c](const QString& d) { c->exportData(QUrl::fromLocalFile(d + u"/scope-roll.tsv"_s)); };
    } else if (name == u"dmm"_s) {
        auto* c = make<DmmController>(s, name);
        c->setAutoRange(true);
        c->setTrendWindow(1000000);
        s.nominal = 5;   // readings per second
        c->setLogFile(QUrl::fromLocalFile(dir + u"/dmm.tsv"_s));
        c->setRecording(true);
    } else if (name == u"bode"_s) {
        auto* c = make<BodeController>(s, name);
        c->setStartFrequency(500);   // below this a point takes more than the 2 s stall limit
        c->setStopFrequency(20000);
        c->setStepsPerDecade(100);   // 300 points a sweep: sweeps start over many times in a soak
        c->setAveragesPerPoint(10);
        s.restartWhenDone = true;   // a sweep ends by itself: start the next one
        s.periodic = [c](const QString& d) { c->exportData(QUrl::fromLocalFile(d + u"/bode.tsv"_s)); };
    } else if (name == u"dsa"_s || name == u"dsa-octave"_s) {
        auto* c = make<DsaController>(s, name);
        c->setAnalysisMode(name == u"dsa"_s ? DsaController::FftAnalysis : DsaController::OctaveAnalysis);
        c->setFrequencySpan(1e9);
        c->setResolutionIndex(99);
        c->setAveragingMode(DsaController::RmsAveraging);
        c->setWaterfallVisible(true);
        c->setWaterfallHistory(1000);
        c->setMaxHold(true);
        c->setMinHold(true);
        c->setCursorsOn(true);
        s.periodic = [c, name](const QString& d) { c->exportData(QUrl::fromLocalFile(d + u"/"_s + name + u".tsv"_s)); };
    } else if (name == u"log"_s) {
        auto* c = make<LogController>(s, name);
        c->setFolder(dir);
        c->setBaseName(u"soak"_s);
        c->setAi0Enabled(true);
        c->setAi1Enabled(true);
        c->setDmmEnabled(false);
        c->setSamplingRate(1000);
        c->setRecordOnRun(true);
        s.nominalRate = [c] { return c->sampleRate() * 2; };
        // The chart keeps up to 20 M samples a channel (160 MB each, 5.5 h at 1 kS/s): 8 bytes x 2 channels x 1 kS/s.
        s.allowedGrowthMbPerHour = 8.0 * 2 * 1000 * 3600 / (1024.0 * 1024.0) * 1.1;
    } else if (name == u"aeq"_s) {
        auto* c = make<AeqController>(s, name);
        c->setRateIndex(99);
        c->setLatencyIndex(99);
        s.nominalRate = nullptr;
    } else if (name == u"ctr"_s) {
        auto* c = make<CtrController>(s, name);
        c->setMeasurement(CtrController::Frequency);
        c->setUpdateInterval(0.01);
    } else if (name == u"ctr-pulse"_s) {
        auto* c = make<CtrController>(s, name);
        c->setCounterFunction(CtrController::PulseTrain);
        c->setPulseFrequency(1e6);
        s.stallCheck = false;
    } else if (name == u"dio"_s) {
        auto* c = make<DioController>(s, name);
        c->setPattern(DioController::Ramp);
        c->setStepInterval(1);
        c->setSampleInterval(1);
        c->setTimelineWindow(3);
    } else if (name == u"gen"_s) {
        auto* c = make<GenController>(s, name);
        c->channel0()->setFrequency(10000);
        c->channel0()->setAmplitude(5);
        c->channel1()->setFrequency(12345);
        c->setOutput(1, true);
        s.countsFrames = false;
        s.nominalRate = [c] { return c->taskRate(); };
#ifdef MYBENCH_STABILITY_POWER
    } else if (name == u"power"_s) {
        // The Power Profiler on the simulated PPK2: 100 kS/s, DUT powered, the whole run kept.
        LmbHub::instance()->select(u"sim:ppk2"_s);
        auto* c = make<PowerController>(s, name);
        c->setDutPower(true);
        s.countsFrames = false;
        s.nominalRate = [c] { return c->sampleRate() > 0 ? c->sampleRate() : 100000.0; };
#endif
    } else {
        return false;
    }
    return true;
}

QStringList profileParts(const QString& profile)
{
    if (profile == u"combo"_s)
        return {u"scope"_s, u"gen"_s, u"dmm"_s};
    return {profile};
}

const QStringList kProfiles = {
#ifdef MYBENCH_STABILITY_POWER
                               u"power"_s,
#endif
                               u"scope"_s, u"scope-hires"_s, u"scope-roll"_s, u"dmm"_s, u"bode"_s, u"dsa"_s, u"dsa-octave"_s,
                               u"log"_s, u"aeq"_s, u"ctr"_s, u"ctr-pulse"_s, u"dio"_s, u"gen"_s, u"combo"_s};

// --- The run ---------------------------------------------------------------------------------

struct Options {
    double duration = 30 * 60;
    double interval = 30;
    double warmup = 5 * 60;
    double window = 20 * 60;
    double stall = 2.0;
    double minRate = 0.95;
    double rssPct = 10;
    double rssMb = 20;
    int fdSlack = 2;
    int threadSlack = 2;
    QString dir;
    QString csv;
    QString json;
};

struct Sample {
    double t = 0, rss = 0;
    int threads = 0, fds = 0;
    double latP99 = 0, latMax = 0;
    std::vector<double> framesPerSecond, rate;   // per subject
};

double median3(const std::vector<double>& v, size_t from, bool last)
{
    std::vector<double> part;
    const size_t n = std::min<size_t>(3, v.size());
    for (size_t i = 0; i < n; ++i)
        part.push_back(last ? v[v.size() - 1 - i] : v[from + i]);
    std::sort(part.begin(), part.end());
    return part[part.size() / 2];
}

int runProfile(const QString& profile, const Options& o)
{
    QStringList failures;
    QStringList failureKeys;
    auto fail = [&](const QString& key, const QString& why) {
        if (!failureKeys.contains(key)) {   // each kind of failure once, with its first occurrence
            failureKeys << key;
            failures << why;
            fprintf(stderr, "FAIL [%s] %s\n", qPrintable(profile), qPrintable(why));
        }
    };

    std::vector<std::unique_ptr<Subject>> subjects;
    for (const QString& part : profileParts(profile)) {
        auto s = std::make_unique<Subject>();
        if (!buildSubject(part, o.dir, *s)) {
            fprintf(stderr, "unknown profile %s\n", qPrintable(part));
            return 2;
        }
        subjects.push_back(std::move(s));
    }

    QElapsedTimer total;
    total.start();
    for (auto& s : subjects) {
        s->controller->run();
        s->sinceProgress.start();
    }

    // Event-loop latency: a 10 ms timer, its lateness is what the UI would feel.
    std::vector<double> latencies;
    double latencyMaxAll = 0;
    QElapsedTimer tick;
    tick.start();
    qint64 expected = 10;
    QTimer latencyTimer;
    latencyTimer.setTimerType(Qt::PreciseTimer);
    latencyTimer.setInterval(10);
    QObject::connect(&latencyTimer, &QTimer::timeout, [&] {
        const double late = std::max<double>(0, double(tick.nsecsElapsed()) / 1e6 - double(expected));
        expected = qint64(double(tick.nsecsElapsed()) / 1e6) + 10;
        latencies.push_back(late);
        latencyMaxAll = std::max(latencyMaxAll, late);
    });
    latencyTimer.start();

    // Heartbeat, every 100 ms: progress and stall detection, instantaneous rate.
    QTimer heartbeat;
    heartbeat.setInterval(100);
    QObject::connect(&heartbeat, &QTimer::timeout, [&] {
        const double t = total.elapsed() / 1000.0;
        for (auto& sp : subjects) {
            Subject& s = *sp;
            InstrumentController& c = *s.controller;
            if (s.restartWhenDone && c.isIdle() && !c.hasError() && !c.isPaused()) {
                ++s.restarts;
                c.run();
                continue;
            }
            if (!c.isRunning() || c.isPaused()) {
                if (t > 3)
                    fail(s.name + u"/left"_s, u"%1 left the running state: %2"_s.arg(s.name, c.hasError() ? c.errorText() : c.pauseReason()));
                continue;
            }
            const qint64 progress = s.countsFrames ? qint64(c.acquisitionCount()) : qint64(c.throughput() > 0 ? 1 : 0);
            if (s.countsFrames ? progress != s.lastProgress : progress > 0) {
                s.lastProgress = progress;
                s.sinceProgress.restart();
            }
            const double gap = double(s.sinceProgress.elapsed());
            if (t > 3 && (s.lastProgress > 0 || t > 10)) {   // the first point of a sweep may take a while
                s.maxGapMs = std::max(s.maxGapMs, gap);
                if (s.stallCheck && gap > o.stall * 1000)
                    fail(s.name + u"/stall"_s, u"%1 stalled: no new data for %2 s at t=%3 s"_s.arg(s.name).arg(gap / 1000, 0, 'f', 1).arg(t, 0, 'f', 0));
            }
            if (t > 6 && !s.nominal && s.nominalRate)
                s.nominal = s.nominalRate();
            if (t > 3) {
                s.rateSum += c.throughput();
                ++s.rateCount;
            }
        }
    });
    heartbeat.start();

    std::vector<Sample> samples;
    QFile csv;
    if (!o.csv.isEmpty()) {
        csv.setFileName(o.csv);
        csv.open(QIODevice::WriteOnly | QIODevice::Truncate);
    }
    QElapsedTimer sinceSample;
    sinceSample.start();
    QTimer sampler;
    sampler.setInterval(int(o.interval * 1000));
    QEventLoop loop;
    QObject::connect(&sampler, &QTimer::timeout, [&] {
        Sample sm;
        sm.t = total.elapsed() / 1000.0;
        sm.rss = rssMb();
        sm.threads = statusValue("Threads:");
        sm.fds = openFds();
        std::sort(latencies.begin(), latencies.end());
        sm.latP99 = latencies.empty() ? 0 : latencies[size_t(double(latencies.size() - 1) * 0.99)];
        sm.latMax = latencies.empty() ? 0 : latencies.back();
        latencies.clear();
        const double dt = std::max(0.001, sinceSample.restart() / 1000.0);
        QString line = u"%1s rss=%2MB threads=%3 fds=%4 lat99=%5ms latmax=%6ms"_s.arg(sm.t, 0, 'f', 0).arg(sm.rss, 0, 'f', 1)
                           .arg(sm.threads).arg(sm.fds).arg(sm.latP99, 0, 'f', 1).arg(sm.latMax, 0, 'f', 1);
        for (auto& sp : subjects) {
            Subject& s = *sp;
            const int frames = s.controller->acquisitionCount();
            const double fps = double(frames - s.framesAtMark) / dt;
            s.framesAtMark = frames;
            const double rate = s.rateCount ? s.rateSum / s.rateCount : 0;
            sm.framesPerSecond.push_back(fps);
            sm.rate.push_back(rate);
            if (sm.t > 6 && s.nominal > 0 && rate < o.minRate * s.nominal)
                fail(s.name + u"/rate"_s, u"%1 moved %2 S/s, below %3 % of nominal %4 S/s (t=%5 s)"_s.arg(s.name).arg(rate, 0, 'f', 0)
                         .arg(o.minRate * 100, 0, 'f', 0).arg(s.nominal, 0, 'f', 0).arg(sm.t, 0, 'f', 0));
            if (sm.t > 6 && fps < s.minFps)
                fail(s.name + u"/fps"_s, u"%1 made %2 frames/s, below the %3 expected (t=%4 s)"_s.arg(s.name).arg(fps, 0, 'f', 1)
                         .arg(s.minFps).arg(sm.t, 0, 'f', 0));
            s.rateSum = 0;
            s.rateCount = 0;
            line += u" | %1 %2 frames/s %3 S/s%4"_s.arg(s.name).arg(fps, 0, 'f', 1).arg(rate, 0, 'f', 0)
                        .arg(s.controller->hasError() ? u" ERROR: "_s + s.controller->errorText() : QString());
            if (s.periodic && s.controller->hasData())   // an export without data is an error toast, not a finding
                s.periodic(o.dir);
        }
        samples.push_back(sm);
        fprintf(stdout, "[%s] %s\n", qPrintable(profile), qPrintable(line));
        fflush(stdout);
        if (csv.isOpen()) {
            csv.write(line.toUtf8() + "\n");
            csv.flush();
        }
    });
    sampler.start();
    QTimer::singleShot(int(o.duration * 1000), &loop, &QEventLoop::quit);
    // Stop early on the first failure of a fatal kind (an instrument gone) to not burn time.
    QTimer abortCheck;
    abortCheck.setInterval(500);
    QObject::connect(&abortCheck, &QTimer::timeout, [&] {
        for (const QString& f : std::as_const(failures))
            if (f.contains(u"left the running state"_s)) {
                loop.quit();
                return;
            }
    });
    abortCheck.start();
    loop.exec();
    sampler.stop();
    heartbeat.stop();
    latencyTimer.stop();
    abortCheck.stop();

    // Verdicts that need the whole run.
    const double end = total.elapsed() / 1000.0;
    QJsonObject summary;
    summary[u"profile"_s] = profile;
    summary[u"duration_s"_s] = end;
    summary[u"samples"_s] = int(samples.size());
    summary[u"event_loop_latency_max_ms"_s] = latencyMaxAll;
    if (latencyMaxAll > 2000)
        fail(u"loop"_s, u"the event loop was blocked for %1 ms"_s.arg(latencyMaxAll, 0, 'f', 0));

    std::vector<Sample> post;
    for (const Sample& sm : samples)
        if (sm.t >= o.warmup && sm.t >= end - o.window)
            post.push_back(sm);
    if (!samples.empty()) {
        summary[u"rss_start_mb"_s] = samples.front().rss;
        summary[u"rss_end_mb"_s] = samples.back().rss;
        summary[u"threads_start"_s] = samples.front().threads;
        summary[u"threads_end"_s] = samples.back().threads;
        summary[u"fds_start"_s] = samples.front().fds;
        summary[u"fds_end"_s] = samples.back().fds;
    }
    const bool conclusive = post.size() >= 6 && (post.back().t - post.front().t) >= 300;
    summary[u"growth_checked"_s] = conclusive;
    if (conclusive) {
        std::vector<double> rss, thr, fd;
        for (const Sample& sm : post) {
            rss.push_back(sm.rss);
            thr.push_back(sm.threads);
            fd.push_back(sm.fds);
        }
        const double r0 = median3(rss, 0, false), r1 = median3(rss, 0, true);
        const double hours = (post.back().t - post.front().t) / 3600.0;
        summary[u"rss_growth_mb"_s] = r1 - r0;
        summary[u"rss_growth_mb_per_hour"_s] = (r1 - r0) / hours;
        double allowed = 0;   // MB per hour that filling buffers may take
        for (auto& sp : subjects)
            allowed += sp->allowedGrowthMbPerHour;
        const double extra = allowed * hours;
        summary[u"rss_allowed_growth_mb"_s] = extra;
        const double growth = (r1 - r0) - extra;
        if (growth > o.rssMb || (r0 > 0 && growth / r0 * 100 > o.rssPct))
            fail(u"rss"_s, u"RSS grew from %1 to %2 MB (%3 MB/h) over %4 min after the warm-up"_s.arg(r0, 0, 'f', 1).arg(r1, 0, 'f', 1)
                     .arg((r1 - r0) / hours, 0, 'f', 1).arg(hours * 60, 0, 'f', 0));
        const double t0 = *std::min_element(thr.begin(), thr.end()), t1 = median3(thr, 0, true);
        if (t1 > t0 + o.threadSlack && thr.back() > thr.front() + o.threadSlack)
            fail(u"threads"_s, u"thread count grew from %1 to %2"_s.arg(thr.front()).arg(thr.back()));
        if (fd.back() > fd.front() + o.fdSlack && median3(fd, 0, true) > median3(fd, 0, false) + o.fdSlack)
            fail(u"fds"_s, u"open file descriptors grew from %1 to %2"_s.arg(fd.front()).arg(fd.back()));
    }
    QJsonArray subjectInfo;
    for (auto& sp : subjects) {
        QJsonObject o2;
        o2[u"name"_s] = sp->name;
        o2[u"nominal_rate"_s] = sp->nominal;
        o2[u"max_gap_ms"_s] = sp->maxGapMs;
        o2[u"frames"_s] = sp->controller->acquisitionCount();
        o2[u"restarts"_s] = sp->restarts;
        double rateAvg = 0;
        const size_t idx = size_t(&sp - subjects.data());
        int n = 0;
        double fpsAvg = 0;
        for (const Sample& sm : samples) {
            if (sm.t < 6) continue;
            rateAvg += sm.rate[idx];
            fpsAvg += sm.framesPerSecond[idx];
            ++n;
        }
        o2[u"mean_rate"_s] = n ? rateAvg / n : 0;
        o2[u"mean_frames_per_s"_s] = n ? fpsAvg / n : 0;
        subjectInfo.append(o2);
    }
    summary[u"subjects"_s] = subjectInfo;

    // Stop, and check that everything ends cleanly (no crash on the way out).
    for (auto& s : subjects)
        s->controller->stop();
    QElapsedTimer stopping;
    stopping.start();
    auto allIdle = [&] {
        return std::all_of(subjects.begin(), subjects.end(), [](auto& s) { return s->controller->isIdle(); });
    };
    while (!allIdle() && stopping.elapsed() < 10000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    if (!allIdle())
        fail(u"stop"_s, u"did not stop within 10 s"_s);
    subjects.clear();   // destructors join the workers

    summary[u"failures"_s] = QJsonArray::fromStringList(failures);
    summary[u"verdict"_s] = failures.isEmpty() ? u"PASS"_s : u"FAIL"_s;
    const QByteArray text = QJsonDocument(summary).toJson(QJsonDocument::Indented);
    fprintf(stdout, "[%s] summary %s\n", qPrintable(profile), text.constData());
    if (!o.json.isEmpty()) {
        QFile f(o.json);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            f.write(text);
    }
    return failures.isEmpty() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"mybench_soak"_s);
    QStandardPaths::setTestModeEnabled(true);

    QCommandLineParser p;
    p.setApplicationDescription(u"Soak test of the instruments on the simulated myDAQ"_s);
    p.addHelpOption();
    p.addPositionalArgument(u"profile"_s, u"scope, scope-hires, scope-roll, dmm, bode, dsa, dsa-octave, log, aeq, ctr, ctr-pulse, dio, gen, combo, or all"_s);
    auto opt = [&](const QString& name, const QString& help, const QString& def) {
        p.addOption({name, help, name, def});
    };
    opt(u"duration"_s, u"Run time (30m, 90s, 1h)"_s, u"30m"_s);
    opt(u"interval"_s, u"Sampling period"_s, u"30s"_s);
    opt(u"warmup"_s, u"Ignored for the growth checks"_s, u"5m"_s);
    opt(u"window"_s, u"Growth is measured over the last"_s, u"20m"_s);
    opt(u"stall"_s, u"Longest allowed silence of an instrument"_s, u"2s"_s);
    opt(u"min-rate"_s, u"Lowest accepted fraction of the nominal data rate"_s, u"0.95"_s);
    opt(u"rss-pct"_s, u"Allowed RSS growth, percent"_s, u"10"_s);
    opt(u"rss-mb"_s, u"Allowed RSS growth, MB"_s, u"20"_s);
    opt(u"fd-slack"_s, u"Allowed file descriptor growth"_s, u"2"_s);
    opt(u"thread-slack"_s, u"Allowed thread growth"_s, u"2"_s);
    opt(u"dir"_s, u"Folder for the files the instruments write (default: a temporary one, removed at the end)"_s, QString());
    opt(u"csv"_s, u"Also write the sample lines here"_s, QString());
    opt(u"json"_s, u"Write the summary here"_s, QString());
    p.addOption({u"list"_s, u"List the profiles"_s});
    p.process(app);

    if (p.isSet(u"list"_s)) {
        for (const QString& n : kProfiles)
            puts(qPrintable(n));
        return 0;
    }
    QStringList profiles = p.positionalArguments();
    if (profiles.isEmpty() || profiles.contains(u"all"_s))
        profiles = kProfiles;

    Options o;
    o.duration = parseSeconds(p.value(u"duration"_s));
    o.interval = parseSeconds(p.value(u"interval"_s));
    o.warmup = parseSeconds(p.value(u"warmup"_s));
    o.window = parseSeconds(p.value(u"window"_s));
    o.stall = parseSeconds(p.value(u"stall"_s));
    o.minRate = p.value(u"min-rate"_s).toDouble();
    o.rssPct = p.value(u"rss-pct"_s).toDouble();
    o.rssMb = p.value(u"rss-mb"_s).toDouble();
    o.fdSlack = p.value(u"fd-slack"_s).toInt();
    o.threadSlack = p.value(u"thread-slack"_s).toInt();
    o.csv = p.value(u"csv"_s);
    o.json = p.value(u"json"_s);

    QTemporaryDir tmp;
    o.dir = p.value(u"dir"_s);
    if (o.dir.isEmpty())
        o.dir = tmp.path();
    else
        QDir().mkpath(o.dir);

    InstrumentController::setRestoreSavedSettings(false);
    DeviceHub::instance()->select(u"sim:0"_s);
    if (!DeviceHub::instance()->isConnected()) {
        fprintf(stderr, "no simulated device\n");
        return 2;
    }

    int worst = 0;
    for (const QString& profile : std::as_const(profiles)) {
        const int rc = runProfile(profile, o);
        worst = std::max(worst, rc);
        DeviceHub::instance()->simulator()->reset();
    }
    return worst;
}
