#include "freeflowfile.h"

#include <mybench/dataexport.h>

#include <QDateTime>
#include <QDir>
#include <QtEndian>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#if defined(Q_OS_UNIX)
#include <unistd.h>
#elif defined(Q_OS_WIN)
#include <io.h>
#endif

using namespace Qt::StringLiterals;

namespace mybench::instruments::logger {

namespace {

constexpr char kMagic[] = "MYBENCH-CAPTURE 1";
constexpr char kDataLine[] = "%%DATA";
constexpr qint64 kSyncIntervalMs = 5000;
constexpr int64_t kReadChunk = 1 << 16;   // frames per step of the converters

template<typename T>
void put(QByteArray& out, T value)
{
    T le = qToLittleEndian(value);
    out.append(reinterpret_cast<const char*>(&le), sizeof(T));
}

void putFloat(QByteArray& out, float value)
{
    quint32 bits;
    std::memcpy(&bits, &value, 4);
    put<quint32>(out, bits);
}

template<typename T>
T get(const char* p)
{
    T v;
    std::memcpy(&v, p, sizeof(T));
    return qFromLittleEndian(v);
}

float getFloat(const char* p)
{
    const quint32 bits = get<quint32>(p);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

void fail(QString* error, const QString& text)
{
    if (error)
        *error = text;
}

}  // namespace

// --- Writer ----------------------------------------------------------------------------------

bool CaptureWriter::open(const QString& path, const CaptureHeader& header, QString* error)
{
    close();
    m_bytes = 0;
    m_frames = 0;
    m_buffer.clear();
    const QFileInfo info(path);
    if (!info.absoluteDir().exists() && !QDir().mkpath(info.absolutePath())) {
        fail(error, QObject::tr("Cannot create folder %1").arg(info.absolutePath()));
        return false;
    }
    if (info.exists()) {
        fail(error, QObject::tr("%1 exists already").arg(path));
        return false;
    }
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::WriteOnly)) {
        fail(error, m_file.errorString());
        return false;
    }
    QByteArray text = QByteArray(kMagic) + '\n';
    text += "Software: " + header.software.toUtf8() + '\n';
    text += "Channels: " + header.channels.join(u", ").toUtf8() + '\n';
    text += "Rate: " + QByteArray::number(header.rate, 'g', 12) + " S/s per channel\n";
    text += "Range: " + QByteArray::number(header.range, 'g', 6) + " V\n";
    text += "Start: " + QByteArray::number(header.startEpoch, 'f', 3) + " (Unix seconds of frame 0)\n";
    text += "Samples: float32 little-endian volts, one frame = one value per channel in the order of Channels\n";
    text += "Blocks: 'D' u32 n, u64 firstFrame, n frames | 'G' u64 firstFrame, u64 lostFrames\n";
    text += QByteArray(kDataLine) + '\n';
    m_buffer = text;
    return flush(error);
}

bool CaptureWriter::writeFrames(const std::vector<std::vector<double>>& data, int64_t firstFrame)
{
    if (!isOpen() || data.empty() || data[0].empty())
        return false;
    const size_t n = data[0].size();
    m_buffer.reserve(m_buffer.size() + int(1 + 4 + 8 + n * data.size() * 4));
    m_buffer.append('D');
    put<quint32>(m_buffer, quint32(n));
    put<quint64>(m_buffer, quint64(firstFrame));
    for (size_t i = 0; i < n; ++i)
        for (const auto& channel : data)
            putFloat(m_buffer, float(channel[i]));
    m_frames += int64_t(n);
    return true;
}

void CaptureWriter::writeGap(int64_t firstFrame, int64_t lostFrames)
{
    if (!isOpen())
        return;
    m_buffer.append('G');
    put<quint64>(m_buffer, quint64(firstFrame));
    put<quint64>(m_buffer, quint64(lostFrames));
}

bool CaptureWriter::flush(QString* error)
{
    if (!m_file.isOpen())
        return false;
    if (!m_buffer.isEmpty()) {
        const qint64 written = m_file.write(m_buffer);
        if (written != m_buffer.size() || !m_file.flush()) {
            fail(error, m_file.errorString());
            m_file.close();
            return false;
        }
        m_bytes += m_buffer.size();
        m_buffer.clear();
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastSync >= kSyncIntervalMs) {
        m_lastSync = now;
#if defined(Q_OS_UNIX)
        ::fsync(m_file.handle());
#elif defined(Q_OS_WIN)
        ::_commit(m_file.handle());
#endif
    }
    return true;
}

void CaptureWriter::close()
{
    if (m_file.isOpen()) {
        flush();
        m_file.close();
    }
    m_buffer.clear();
}

// --- Reader ----------------------------------------------------------------------------------

bool CaptureReader::open(const QString& path, QString* error)
{
    m_file.close();
    m_blocks.clear();
    m_gaps.clear();
    m_header = {};
    m_totalFrames = 0;
    m_truncated = false;
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::ReadOnly)) {
        fail(error, m_file.errorString());
        return false;
    }
    // Header lines up to %%DATA.
    bool first = true;
    bool complete = false;
    while (!m_file.atEnd() && m_file.pos() < 65536) {
        const QByteArray line = m_file.readLine(4096).trimmed();
        if (first) {
            if (line != kMagic) {
                fail(error, QObject::tr("%1 is not a mybench capture file").arg(path));
                m_file.close();
                return false;
            }
            first = false;
            continue;
        }
        if (line == kDataLine) {
            complete = true;
            break;
        }
        const int colon = line.indexOf(':');
        if (colon < 0)
            continue;
        const QString key = QString::fromUtf8(line.left(colon)).trimmed();
        const QString value = QString::fromUtf8(line.mid(colon + 1)).trimmed();
        if (key == u"Software")
            m_header.software = value;
        else if (key == u"Channels")
            m_header.channels = value.split(u',', Qt::SkipEmptyParts).replaceInStrings(QRegularExpression(u"^\\s+|\\s+$"_s), {});
        else if (key == u"Rate")
            m_header.rate = value.section(u' ', 0, 0).toDouble();
        else if (key == u"Range")
            m_header.range = value.section(u' ', 0, 0).toDouble();
        else if (key == u"Start")
            m_header.startEpoch = value.section(u' ', 0, 0).toDouble();
    }
    if (!complete || m_header.channels.isEmpty() || !(m_header.rate > 0)) {
        fail(error, QObject::tr("%1 has a damaged header").arg(path));
        m_file.close();
        return false;
    }
    const int nch = int(m_header.channels.size());
    const qint64 size = m_file.size();
    int64_t expected = 0;   // next frame number without a gap
    while (m_file.pos() < size) {
        char tag;
        if (m_file.read(&tag, 1) != 1)
            break;
        if (tag == 'D') {
            char head[12];
            if (m_file.read(head, 12) != 12) {
                m_truncated = true;
                break;
            }
            const int64_t n = get<quint32>(head);
            const int64_t firstFrame = int64_t(get<quint64>(head + 4));
            const qint64 offset = m_file.pos();
            if (offset + n * nch * 4 > size) {
                m_truncated = true;
                break;
            }
            if (firstFrame > expected)   // a jump nobody announced
                m_gaps.push_back({expected, firstFrame - expected});
            m_blocks.push_back({offset, firstFrame, n});
            expected = firstFrame + n;
            m_file.seek(offset + n * nch * 4);
        } else if (tag == 'G') {
            char body[16];
            if (m_file.read(body, 16) != 16) {
                m_truncated = true;
                break;
            }
            const int64_t at = int64_t(get<quint64>(body));
            const int64_t lost = int64_t(get<quint64>(body + 8));
            m_gaps.push_back({at, lost});
            expected = std::max(expected, at + lost);
        } else {
            m_truncated = true;   // not a block: stop at the last good one
            break;
        }
    }
    // A gap announced by 'G' and then seen as a jump again must count once.
    std::sort(m_gaps.begin(), m_gaps.end(), [](const CaptureGap& a, const CaptureGap& b) { return a.firstFrame < b.firstFrame; });
    m_gaps.erase(std::unique(m_gaps.begin(), m_gaps.end(),
                             [](const CaptureGap& a, const CaptureGap& b) { return a.firstFrame == b.firstFrame; }),
                 m_gaps.end());
    m_totalFrames = expected;
    return true;
}

int64_t CaptureReader::lostFrames() const
{
    int64_t total = 0;
    for (const CaptureGap& g : m_gaps)
        total += g.lostFrames;
    return total;
}

std::vector<std::vector<float>> CaptureReader::read(int64_t first, int64_t count)
{
    const size_t nch = size_t(m_header.channels.size());
    first = std::max<int64_t>(0, first);
    count = std::clamp<int64_t>(count, 0, std::max<int64_t>(0, m_totalFrames - first));
    std::vector<std::vector<float>> out(nch, std::vector<float>(size_t(count), std::numeric_limits<float>::quiet_NaN()));
    if (!isOpen() || count == 0)
        return out;
    QByteArray bytes;
    for (const Block& b : m_blocks) {
        const int64_t from = std::max(first, b.first);
        const int64_t to = std::min(first + count, b.first + b.count);
        if (from >= to)
            continue;
        const qint64 bytesPerFrame = qint64(nch) * 4;
        if (!m_file.seek(b.offset + (from - b.first) * bytesPerFrame))
            break;
        bytes = m_file.read((to - from) * bytesPerFrame);
        if (bytes.size() != (to - from) * bytesPerFrame)
            break;
        const char* p = bytes.constData();
        for (int64_t f = from; f < to; ++f)
            for (size_t c = 0; c < nch; ++c, p += 4)
                out[c][size_t(f - first)] = getFloat(p);
    }
    return out;
}

// --- Converters ------------------------------------------------------------------------------

bool exportCsv(const QString& capture, const QString& output, char delimiter, int64_t first, int64_t count,
               QString* error, const Progress& progress)
{
    CaptureReader reader;
    if (!reader.open(capture, error))
        return false;
    first = std::clamp<int64_t>(first, 0, reader.frames());
    if (count < 0 || first + count > reader.frames())
        count = reader.frames() - first;
    if (QFileInfo::exists(output)) {
        fail(error, QObject::tr("%1 exists already").arg(output));
        return false;
    }
    QFile file(output);
    if (!file.open(QIODevice::WriteOnly)) {
        fail(error, file.errorString());
        return false;
    }
    const CaptureHeader& h = reader.header();
    const QByteArray sep(1, delimiter);
    QByteArray head;
    head += "# MYBENCH capture converted to text\n";
    head += "# Source: " + QFileInfo(capture).fileName().toUtf8() + "\n";
    head += "# Sample rate: " + QByteArray::number(h.rate, 'g', 12) + " S/s\n";
    head += "# Range: +/-" + QByteArray::number(h.range, 'g', 6) + " V\n";
    head += "# Start: " + QDateTime::fromMSecsSinceEpoch(qint64(h.startEpoch * 1000)).toString(Qt::ISODateWithMs).toUtf8() + "\n";

    for (const CaptureGap& g : reader.gaps()) {
        if (g.firstFrame + g.lostFrames <= first || g.firstFrame >= first + count)
            continue;
        head += "# GAP: " + QByteArray::number(double(g.firstFrame) / h.rate, 'f', 6) + " s, "
                + QByteArray::number(qlonglong(g.lostFrames)) + " samples lost\n";

    }
    if (reader.truncated())
        head += "# The capture file ends inside a block (cut off); the rest was read.\n";
    head += "Time (s)";
    for (const QString& name : h.channels)
        head += sep + name.toUtf8() + " (V)";
    head += "\n";
    file.write(head);
    QByteArray line;
    for (int64_t pos = 0; pos < count; pos += kReadChunk) {
        const int64_t n = std::min(kReadChunk, count - pos);
        const auto data = reader.read(first + pos, n);
        QByteArray chunk;
        chunk.reserve(int(n * 24 * (1 + data.size())));
        for (int64_t i = 0; i < n; ++i) {
            if (std::isnan(data[0][size_t(i)]))
                continue;   // in a gap
            chunk += QByteArray::number(double(first + pos + i) / h.rate, 'g', 12);
            for (const auto& channel : data)
                chunk += sep + QByteArray::number(double(channel[size_t(i)]), 'g', 7);
            chunk += '\n';
        }
        if (file.write(chunk) != chunk.size()) {
            fail(error, file.errorString());
            return false;
        }
        if (progress && !progress(double(pos + n) / double(std::max<int64_t>(1, count)))) {
            file.close();
            QFile::remove(output);
            fail(error, QObject::tr("Cancelled"));
            return false;
        }
    }
    return true;
}

bool exportWav(const QString& capture, const QString& output, int64_t first, int64_t count, QString* error,
               const Progress& progress)
{
    CaptureReader reader;
    if (!reader.open(capture, error))
        return false;
    first = std::clamp<int64_t>(first, 0, reader.frames());
    if (count < 0 || first + count > reader.frames())
        count = reader.frames() - first;
    const CaptureHeader& h = reader.header();
    const int64_t nch = h.channels.size();
    const int64_t dataBytes = count * nch * 2;
    if (dataBytes >= (int64_t(1) << 32) - 64) {
        fail(error, QObject::tr("Too long for one WAV file (4 GB): export a part"));
        return false;
    }
    if (QFileInfo::exists(output)) {
        fail(error, QObject::tr("%1 exists already").arg(output));
        return false;
    }
    QFile file(output);
    if (!file.open(QIODevice::WriteOnly)) {
        fail(error, file.errorString());
        return false;
    }
    QByteArray head;
    head += "RIFF";
    put<quint32>(head, quint32(36 + dataBytes));
    head += "WAVEfmt ";
    put<quint32>(head, 16);
    put<quint16>(head, 1);   // PCM
    put<quint16>(head, quint16(nch));
    put<quint32>(head, quint32(std::llround(h.rate)));
    put<quint32>(head, quint32(std::llround(h.rate) * nch * 2));
    put<quint16>(head, quint16(nch * 2));
    put<quint16>(head, 16);
    head += "data";
    put<quint32>(head, quint32(dataBytes));
    file.write(head);
    const double scale = h.range > 0 ? 32767.0 / h.range : 0;
    for (int64_t pos = 0; pos < count; pos += kReadChunk) {
        const int64_t n = std::min(kReadChunk, count - pos);
        const auto data = reader.read(first + pos, n);
        QByteArray chunk;
        chunk.reserve(int(n * nch * 2));
        for (int64_t i = 0; i < n; ++i)
            for (const auto& channel : data) {
                const float v = channel[size_t(i)];
                put<qint16>(chunk, std::isnan(v) ? qint16(0) : qint16(std::clamp(std::lround(double(v) * scale), -32768L, 32767L)));
            }
        if (file.write(chunk) != chunk.size()) {
            fail(error, file.errorString());
            return false;
        }
        if (progress && !progress(double(pos + n) / double(std::max<int64_t>(1, count)))) {
            file.close();
            QFile::remove(output);
            fail(error, QObject::tr("Cancelled"));
            return false;
        }
    }
    return true;
}

}  // namespace mybench::instruments::logger
