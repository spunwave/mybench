// LogController: the Data Logger (docs/instruments/log.md, help docs/help/log.md), MYBENCH's
// version of the ELVISmx "Data Logger" featured application.
//
// Run acquires AI 0 / AI 1 continuously at 1..1000 S/s (and optionally the isolated DMM at its
// own pace) into a growing chart recording (TraceBuffer min/max pyramid: hours of data, any zoom
// in O(pixels)) with per-channel statistics. Record streams the same samples to a delimited text
// file while running (header with metadata, rows flushed after every block, synced every 5 s:
// crash-safe); Pause suspends writing; the file is closed by Stop recording, Stop or the
// optional duration limit.
//
// Free-flow capture: above 1 kS/s the same run is a gap-free stream of AI 0 / AI 1 up to the
// device limit (200 kS/s per channel): the chart keeps the newest kChartSamples per channel
// (a bounded window, older data only on disk), Record writes a compact binary capture file
// (freeflowfile.h) that is opened again to scroll back and converted to CSV / WAV. Samples the
// host does not get (task overflow) are never hidden: the chart shows a break, the file a gap
// record, and gapCount / lostSamples / gaps say how much.
#pragma once

#include "freeflowfile.h"
#include "logfile.h"

#include <mybench/instrumentcontroller.h>
#include <mybench/instrumentregistry.h>
#include <mybench/plot/tracebuffer.h>
#include <mybench/worker.h>

#include <QDateTime>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>

namespace mybench::instruments {

class LogController : public InstrumentController
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by the InstrumentRegistry")

    // --- Settings ---------------------------------------------------------------------------
    Q_PROPERTY(bool ai0Enabled READ ai0Enabled WRITE setAi0Enabled NOTIFY channelsChanged)
    Q_PROPERTY(bool ai1Enabled READ ai1Enabled WRITE setAi1Enabled NOTIFY channelsChanged)
    Q_PROPERTY(bool dmmEnabled READ dmmEnabled WRITE setDmmEnabled NOTIFY channelsChanged)
    Q_PROPERTY(int dmmFunction READ dmmFunction WRITE setDmmFunction NOTIFY dmmChanged)
    Q_PROPERTY(int dmmRange READ dmmRange WRITE setDmmRange NOTIFY dmmChanged)   // 0 = Auto, n = nth range
    Q_PROPERTY(double samplingRate READ samplingRate WRITE setSamplingRate NOTIFY samplingRateChanged)
    Q_PROPERTY(double maximum READ maximum WRITE setMaximum NOTIFY limitsChanged)
    Q_PROPERTY(double minimum READ minimum WRITE setMinimum NOTIFY limitsChanged)
    Q_PROPERTY(bool autoScale READ autoScale WRITE setAutoScale NOTIFY autoScaleChanged)
    Q_PROPERTY(QString folder READ folder WRITE setFolder NOTIFY fileSettingsChanged)
    Q_PROPERTY(QString baseName READ baseName WRITE setBaseName NOTIFY fileSettingsChanged)
    Q_PROPERTY(bool appendTimestamp READ appendTimestamp WRITE setAppendTimestamp NOTIFY fileSettingsChanged)
    Q_PROPERTY(FileFormat fileFormat READ fileFormat WRITE setFileFormat NOTIFY fileSettingsChanged)
    // NativeLayout: MYBENCH's own file (log.md 4). ElvismxLayout: the ELVISmx Data Logger layout
    // (log.md 8.2): `Time`/`myDAQ1/ai0` header row, absolute date-time + E-notation cells,
    // TAB, CR LF, `.txt`; AI channels only. appendToExisting adds to the named file (ELVISmx does).
    Q_PROPERTY(FileLayout fileLayout READ fileLayout WRITE setFileLayout NOTIFY fileSettingsChanged)
    // The single "Format" choice of the UI (Tab / CSV / ELVISmx text), derived from fileLayout and
    // fileFormat (which stay the stored settings, so old sessions with layout=ELVISmx restore as
    // the ELVISmx format).
    Q_PROPERTY(FileType fileType READ fileType WRITE setFileType NOTIFY fileSettingsChanged STORED false)
    Q_PROPERTY(bool appendToExisting READ appendToExisting WRITE setAppendToExisting NOTIFY fileSettingsChanged)
    Q_PROPERTY(bool timestampColumn READ timestampColumn WRITE setTimestampColumn NOTIFY fileSettingsChanged)
    Q_PROPERTY(bool recordOnRun READ recordOnRun WRITE setRecordOnRun NOTIFY fileSettingsChanged)
    Q_PROPERTY(bool stopAfterEnabled READ stopAfterEnabled WRITE setStopAfterEnabled NOTIFY fileSettingsChanged)
    Q_PROPERTY(double stopAfterMinutes READ stopAfterMinutes WRITE setStopAfterMinutes NOTIFY fileSettingsChanged)

    // --- Derived ------------------------------------------------------------------------------
    Q_PROPERTY(QStringList dmmFunctionNames READ dmmFunctionNames CONSTANT)
    Q_PROPERTY(QStringList dmmRangeNames READ dmmRangeNames NOTIFY dmmChanged)   // "Auto", "60 V"...
    Q_PROPERTY(QString dmmUnit READ dmmUnit NOTIFY dmmChanged)
    Q_PROPERTY(double hardwareRange READ hardwareRange NOTIFY limitsChanged)     // ±2 or ±10 V
    Q_PROPERTY(double coercedRate READ coercedRate NOTIFY samplingRateChanged)
    Q_PROPERTY(QString chartCapacity READ chartCapacity NOTIFY samplingRateChanged)   // "5 h 33 min"
    // Free-flow budget (see plan()): what the chosen channels and rate cost, and what is refused.
    Q_PROPERTY(bool freeFlow READ freeFlow NOTIFY samplingRateChanged)             // rate above 1 kS/s
    Q_PROPERTY(double maxRate READ maxRate NOTIFY samplingRateChanged)             // S/s per channel
    Q_PROPERTY(QString budgetText READ budgetText NOTIFY budgetChanged)            // "2 x 200 kS/s · USB 0.8 MB/s · file 1.6 MB/s · window 50 s"
    Q_PROPERTY(QString problemText READ problemText NOTIFY budgetChanged)          // why Run / Record is refused, else empty
    Q_PROPERTY(QString warningText READ warningText NOTIFY budgetChanged)          // allowed but risky, else empty
    Q_PROPERTY(double fileBytesPerSecond READ fileBytesPerSecond NOTIFY budgetChanged)
    Q_PROPERTY(QString nextFilePath READ nextFilePath NOTIFY fileSettingsChanged)
    Q_PROPERTY(QString fileExtension READ fileExtension NOTIFY fileSettingsChanged)

    // --- Recording state and results (not settings) ---------------------------------------
    Q_PROPERTY(bool recording READ recording NOTIFY recordingChanged)
    Q_PROPERTY(bool recordPaused READ recordPaused NOTIFY recordingChanged)
    Q_PROPERTY(bool recordPending READ recordPending NOTIFY recordingChanged)   // Record pressed, file not open yet
    Q_PROPERTY(QString recordFile READ recordFile NOTIFY recordingChanged)      // current (or last) file
    Q_PROPERTY(double recordBytes READ recordBytes NOTIFY recordProgressChanged)
    Q_PROPERTY(double recordRows READ recordRows NOTIFY recordProgressChanged)
    Q_PROPERTY(double recordSeconds READ recordSeconds NOTIFY recordProgressChanged)   // recorded time
    Q_PROPERTY(double runSeconds READ runSeconds NOTIFY recordProgressChanged)         // acquired time
    // [{ key: "ai0", name: "AI 0", unit: "V", last, minimum, maximum, mean, deviation, count, overload }]
    Q_PROPERTY(QVariantList channelStats READ channelStats NOTIFY statsChanged)
    // Gaps of this run: [{ at: s since the start, lost: samples per channel, seconds }], the newest 200.
    Q_PROPERTY(int gapCount READ gapCount NOTIFY gapsChanged)
    Q_PROPERTY(double lostSamples READ lostSamples NOTIFY gapsChanged)           // per channel, all gaps
    Q_PROPERTY(double lostSeconds READ lostSeconds NOTIFY gapsChanged)
    Q_PROPERTY(QVariantList gaps READ gaps NOTIFY gapsChanged)
    Q_PROPERTY(double bufferFill READ bufferFill NOTIFY recordProgressChanged)   // 0..1 of the device buffer unread (peak)
    // The capture file opened for scrolling back (openRecording()).
    Q_PROPERTY(QString openedFile READ openedFile NOTIFY openedChanged)
    Q_PROPERTY(double openedDuration READ openedDuration NOTIFY openedChanged)   // s, whole file
    Q_PROPERTY(double openedStart READ openedStart NOTIFY openedChanged)         // s, first second in the chart
    Q_PROPERTY(double openedLostSeconds READ openedLostSeconds NOTIFY openedChanged)
    Q_PROPERTY(mybench::plot::TraceBuffer* ai0 READ ai0 CONSTANT)
    Q_PROPERTY(mybench::plot::TraceBuffer* ai1 READ ai1 CONSTANT)
    Q_PROPERTY(mybench::plot::TraceBuffer* dmm READ dmm CONSTANT)

public:
    enum FileFormat { TabSeparated, CommaSeparated };
    Q_ENUM(FileFormat)
    enum FileLayout { NativeLayout, ElvismxLayout, CaptureLayout };
    Q_ENUM(FileLayout)
    enum FileType { TabFile, CsvFile, ElvismxFile, CaptureFile };
    Q_ENUM(FileType)

    LogController();
    // The key value while recording: "REC 00:12:30".
    static QString keyValueText(qint64 seconds);
    ~LogController() override;

    static constexpr qsizetype kChartSamples = 20'000'000;   // per AI channel (160 MB)
    static constexpr double kFreeFlowRate = 1000;            // above this rate: free-flow
    static constexpr double kMaxTextRate = 10000;            // text files: S/s per channel at most (rows are formatted one by one)
    static constexpr double kMaxDmmRate = 1000;              // the meter shares the loop: slow rates only
    static constexpr double kMinFreeBytes = 200e6;           // a recording stops, one is refused, below this free space

    bool ai0Enabled() const { return m_ai0Enabled; }
    void setAi0Enabled(bool enabled);
    bool ai1Enabled() const { return m_ai1Enabled; }
    void setAi1Enabled(bool enabled);
    bool dmmEnabled() const { return m_dmmEnabled; }
    void setDmmEnabled(bool enabled);
    int dmmFunction() const { return m_dmmFunction; }
    void setDmmFunction(int function);
    int dmmRange() const { return m_dmmRange; }
    void setDmmRange(int range);
    double samplingRate() const { return m_sampleRate; }
    void setSamplingRate(double rate);
    double maximum() const { return m_maximum; }
    void setMaximum(double volts);
    double minimum() const { return m_minimum; }
    void setMinimum(double volts);
    bool autoScale() const { return m_autoScale; }
    void setAutoScale(bool autoScale);
    QString folder() const { return m_folder; }
    void setFolder(const QString& folder);
    QString baseName() const { return m_baseName; }
    void setBaseName(const QString& name);
    bool appendTimestamp() const { return m_appendTimestamp; }
    void setAppendTimestamp(bool append);
    FileFormat fileFormat() const { return m_fileFormat; }
    void setFileFormat(FileFormat format);
    FileLayout fileLayout() const { return m_fileLayout; }
    void setFileLayout(FileLayout layout);
    FileType fileType() const;
    void setFileType(FileType type);
    bool appendToExisting() const { return m_appendToExisting; }
    void setAppendToExisting(bool append);
    bool timestampColumn() const { return m_timestampColumn; }
    void setTimestampColumn(bool enabled);
    bool recordOnRun() const { return m_recordOnRun; }
    void setRecordOnRun(bool record);
    bool stopAfterEnabled() const { return m_stopAfterEnabled; }
    void setStopAfterEnabled(bool enabled);
    double stopAfterMinutes() const { return m_stopAfterMinutes; }
    void setStopAfterMinutes(double minutes);

    QStringList dmmFunctionNames() const;
    QStringList dmmRangeNames() const;
    QString dmmUnit() const;
    double hardwareRange() const;
    double coercedRate() const;
    QString chartCapacity() const;
    QString nextFilePath() const;
    QString fileExtension() const;
    bool freeFlow() const { return m_sampleRate > kFreeFlowRate; }
    double maxRate() const;
    QString budgetText() const;
    QString problemText() const { return problem(true); }
    QString warningText() const;
    double fileBytesPerSecond() const;
    int gapCount() const { return m_gapCount; }
    double lostSamples() const { return m_lostSamples; }
    double lostSeconds() const;
    QVariantList gaps() const { return m_gaps; }
    double bufferFill() const { return m_bufferFill; }
    QString openedFile() const { return m_openedFile; }
    double openedDuration() const { return m_openedDuration; }
    double openedStart() const { return m_openedStart; }
    double openedLostSeconds() const { return m_openedLost; }

    bool recording() const { return m_recording; }
    bool recordPaused() const { return m_recordPaused; }
    bool recordPending() const { return m_recordPending; }
    QString recordFile() const { return m_recordFile; }
    double recordBytes() const { return m_recordBytes; }
    double recordRows() const { return m_recordRows; }
    double recordSeconds() const { return m_recordSeconds; }
    double runSeconds() const { return m_runSeconds; }
    QVariantList channelStats() const { return m_channelStats; }
    mybench::plot::TraceBuffer* ai0() { return &m_ai0; }
    mybench::plot::TraceBuffer* ai1() { return &m_ai1; }
    mybench::plot::TraceBuffer* dmm() { return &m_dmm; }

    // Record (the ELVISmx "Log" toggle): opens a new file and streams to it; starts the logger
    // when idle.
    Q_INVOKABLE void startRecording();
    Q_INVOKABLE void stopRecording();
    Q_INVOKABLE void setRecordPaused(bool paused);
    // Empties the chart and the statistics (the file is not affected).
    Q_INVOKABLE void clearChart();
    // Local folder path of a QML folder URL.
    Q_INVOKABLE void setFolderUrl(const QUrl& url);
    Q_INVOKABLE QUrl folderUrl() const;
    // Scrolling back: loads a capture file into the chart (stopped logger only). A file longer
    // than the chart window is read from `startSeconds` for one window; the rest stays on disk.
    // Returns an empty string, or why it failed.
    Q_INVOKABLE QString openRecording(const QUrl& file, double startSeconds = 0);
    // Converts a capture file (the opened one when `source` is empty) to text or WAV, all of it
    // or [fromSeconds, fromSeconds + seconds). `kind`: "csv", "tsv" or "wav". Streams: no memory
    // growth. Returns an empty string, or why it failed.
    Q_INVOKABLE QString convertRecording(const QUrl& source, const QUrl& target, const QString& kind,
                                         double fromSeconds = 0, double seconds = -1);

    // Tests: the chart window (samples per channel) and the device buffer (seconds) of the next
    // run, and a stall of the worker that makes the buffer overflow (a gap on demand).
    void setChartSamples(qsizetype samples) { m_chartSamples = std::max<qsizetype>(1000, samples); }
    qsizetype chartSamples() const { return m_chartSamples; }
    void setBufferSeconds(double seconds) { m_bufferSeconds = seconds; }
    void stallWorker(double seconds);

signals:
    void channelsChanged();
    void dmmChanged();
    void samplingRateChanged();
    void limitsChanged();
    void autoScaleChanged();
    void fileSettingsChanged();
    void recordingChanged();
    void recordProgressChanged();
    void statsChanged();
    void gapsChanged();
    void budgetChanged();
    void openedChanged();

protected:
    WorkerFunction createWorker() override;
    void onFinished() override;
    DataTable exportTable() const override;

private:
    // UI thread -> worker commands (in order).
    struct Command {
        enum Kind { Open, Close, Pause, Resume, Clear, Stall } kind;
        QString path;
        QStringList comments;
        double seconds = 0;   // Stall
    };
    struct Commands {
        std::mutex mutex;
        std::deque<Command> queue;
        void push(Command c)
        {
            std::lock_guard lock(mutex);
            queue.push_back(std::move(c));
        }
        std::deque<Command> takeAll()
        {
            std::lock_guard lock(mutex);
            return std::exchange(queue, {});
        }
    };

    void updateResources();
    void updateSummary();
    void restartIfRunning();
    // The reasons the chosen setup cannot run (`forRecording`: also those of the file), or empty.
    QString problem(bool forRecording) const;
    Command openCommand();
    QStringList headerComments() const;
    void setRecordingState(bool recording, bool paused, bool pending);

    bool m_ai0Enabled = true;
    bool m_ai1Enabled = false;
    bool m_dmmEnabled = false;
    int m_dmmFunction = 0;
    int m_dmmRange = 0;
    double m_sampleRate = 1000;   // ELVISmx default (log.md 2, observed)
    double m_maximum = 10;
    double m_minimum = -10;
    bool m_autoScale = true;
    QString m_folder;
    QString m_baseName = QStringLiteral("log");
    bool m_appendTimestamp = true;
    FileFormat m_fileFormat = TabSeparated;
    FileLayout m_fileLayout = NativeLayout;
    bool m_appendToExisting = false;
    bool m_timestampColumn = false;
    bool m_recordOnRun = false;
    bool m_stopAfterEnabled = false;
    double m_stopAfterMinutes = 60;

    bool m_recording = false;
    bool m_recordPaused = false;
    bool m_recordPending = false;
    bool m_armRecord = false;
    QString m_recordFile;
    double m_recordBytes = 0;
    double m_recordRows = 0;
    double m_recordSeconds = 0;
    double m_runSeconds = 0;
    QVariantList m_channelStats;
    std::shared_ptr<Commands> m_commands = std::make_shared<Commands>();
    qsizetype m_chartSamples = kChartSamples;
    double m_bufferSeconds = 10;
    int m_gapCount = 0;
    double m_lostSamples = 0;
    double m_gapRate = 1;
    QVariantList m_gaps;
    double m_bufferFill = 0;
    QString m_openedFile;
    double m_openedDuration = 0;
    double m_openedStart = 0;
    double m_openedLost = 0;
    mybench::plot::TraceBuffer m_ai0;
    mybench::plot::TraceBuffer m_ai1;
    mybench::plot::TraceBuffer m_dmm;
};

void registerLog(InstrumentRegistry& registry);

}  // namespace mybench::instruments
