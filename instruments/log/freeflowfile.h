// Free-flow capture file (docs/help/log.md "Free-flow capture"): a compact binary recording of
// AI 0 / AI 1 that the Data Logger writes while it runs at rates a text file cannot follow, with
// a reader that never loads the whole file, and CSV / WAV converters that stream.
//
// Layout (all numbers little-endian):
//   header   text, UTF-8, one `Key: value` per line, first line `MYBENCH-CAPTURE 1`, ends with a
//            line `%%DATA`; Keys: Channels, Rate (S/s per channel), Range (V, +/-), Start
//            (Unix seconds), Software, Samples (always `float32 volts, one frame = one value per
//            channel in the order of Channels`)
//   blocks   'D' u32 n, u64 firstFrame, then n frames of float32 per channel   (data)
//            'G' u64 firstFrame, u64 lostFrames                                (a gap: samples
//            the host did not get; the next 'D' continues at firstFrame + lostFrames)
// Frame numbers count from 0 at the start of the capture, so time = frame / Rate. A file cut off
// in the middle of a block (crash, full disk) is read up to the last complete block. A jump in
// the frame numbers that no 'G' block explains is reported as a gap too.
#pragma once

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <vector>

namespace mybench::instruments::logger {

struct CaptureHeader {
    QStringList channels;      // "AI 0", "AI 1"
    double rate = 1000;        // S/s per channel
    double range = 10;         // volts, +/- full scale of the input range
    double startEpoch = 0;     // Unix seconds of frame 0
    QString software;          // "MYBENCH 0.2.0 - Data Logger"
};

struct CaptureGap {
    int64_t firstFrame = 0;
    int64_t lostFrames = 0;
};

class CaptureWriter
{
public:
    CaptureWriter() = default;
    ~CaptureWriter() { close(); }
    CaptureWriter(const CaptureWriter&) = delete;
    CaptureWriter& operator=(const CaptureWriter&) = delete;

    // Creates the file (fails if it exists) and writes the header.
    bool open(const QString& path, const CaptureHeader& header, QString* error = nullptr);
    bool isOpen() const { return m_file.isOpen(); }
    QString path() const { return m_file.fileName(); }
    // data[channel][i]; one 'D' block starting at frame `firstFrame`.
    bool writeFrames(const std::vector<std::vector<double>>& data, int64_t firstFrame);
    void writeGap(int64_t firstFrame, int64_t lostFrames);
    // Hands the buffered blocks to the operating system (and syncs to disk every few seconds).
    bool flush(QString* error = nullptr);
    void close();
    int64_t bytes() const { return m_bytes + m_buffer.size(); }
    int64_t frames() const { return m_frames; }   // frames written (gaps not counted)

private:
    QFile m_file;
    QByteArray m_buffer;
    int64_t m_bytes = 0;
    int64_t m_frames = 0;
    qint64 m_lastSync = 0;
};

class CaptureReader
{
public:
    // Reads the header and indexes the blocks (seeks over the data; fast on any size).
    bool open(const QString& path, QString* error = nullptr);
    bool isOpen() const { return m_file.isOpen(); }
    const CaptureHeader& header() const { return m_header; }
    int64_t frames() const { return m_totalFrames; }               // including gaps
    int64_t lostFrames() const;
    const std::vector<CaptureGap>& gaps() const { return m_gaps; }
    bool truncated() const { return m_truncated; }                  // cut off inside a block
    double duration() const { return m_header.rate > 0 ? double(m_totalFrames) / m_header.rate : 0; }
    // Frames [first, first + count) as data[channel][i]; frames inside a gap are NaN. The count
    // is cut to the end of the file.
    std::vector<std::vector<float>> read(int64_t first, int64_t count);

private:
    struct Block {
        qint64 offset;     // of the first float
        int64_t first;
        int64_t count;
    };
    QFile m_file;
    CaptureHeader m_header;
    std::vector<Block> m_blocks;
    std::vector<CaptureGap> m_gaps;
    int64_t m_totalFrames = 0;
    bool m_truncated = false;
};

// Text layouts of the converters. `progress` (0..1) may be empty; return false from it to cancel.
using Progress = std::function<bool(double)>;

// Frames [first, first + count) (count < 0: to the end) as delimited text: `#` header lines
// (with the gaps), then `Time (s)<delimiter>AI 0 (V)...`; gap frames are left out, so the time
// column jumps over them.
bool exportCsv(const QString& capture, const QString& output, char delimiter, int64_t first, int64_t count,
               QString* error = nullptr, const Progress& progress = {});

// The same frames as a 16-bit PCM WAV at the capture's rate (volts / range * 32767; gaps are
// silence). Fails over 4 GB of data: export a part.
bool exportWav(const QString& capture, const QString& output, int64_t first, int64_t count,
               QString* error = nullptr, const Progress& progress = {});

}  // namespace mybench::instruments::logger
