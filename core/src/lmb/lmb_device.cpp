#include "mydaq/lmb_device.h"

#include "bench/lmb.h"

#include <libmybench/facets.h>

#include <QDateTime>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>

using namespace Qt::StringLiterals;

namespace mydaq {

namespace lmbdev {

// Shared by the device and its tasks, so a task may outlive the Device object.
struct State {
    std::shared_ptr<bench::lmb::Device> device;
    DeviceInfo info;
    const lmb_analog_input* ai = nullptr;
    const lmb_analog_output* ao = nullptr;
    const lmb_digital_io* dio = nullptr;
    const lmb_counter* ctr = nullptr;
    const lmb_frequency_output* fo = nullptr;
    const lmb_dmm* dmm = nullptr;
    const lmb_maintenance* mt = nullptr;
    // The Device contract's reservations (a facet would silently replace its task).
    std::atomic<bool> aiTask{false};
    std::atomic<bool> aoTask{false};
    std::atomic<bool> ctrTask{false};

    void requireConnected() const
    {
        if (!device->isConnected())
            throw DeviceError(DeviceError::NotConnected, u"The myDAQ was disconnected"_s);
    }
};

}  // namespace lmbdev

namespace {

using Clock = std::chrono::steady_clock;
using lmbdev::State;

// An info, state or config struct for a facet: zeroed, `size` set (LMB_SIZED without C++'s
// missing-initializer warnings).
template <typename T>
T sized()
{
    T t{};
    t.size = sizeof(T);
    return t;
}

// libmybench status -> DeviceError, with the app's sentence for the cases it words itself.
[[noreturn]] void raise(int rc, const QString& what)
{
    throw DeviceError(bench::lmb::statusToCode(rc), bench::lmb::statusMessage(rc, what));
}

void check(int rc, const QString& what)
{
    if (rc < 0)
        raise(rc, what);
}

template <typename F>
const F* facetOf(const bench::lmb::Device& device, bench::lmb::Facet kind)
{
    return static_cast<const F*>(device.facet(kind));
}

DeviceError notSupportedHere(const QString& what)
{
    return DeviceError(DeviceError::NotSupported, what + u" is not supported by this device"_s);
}

uint32_t channelOf(AiChannel ch) { return uint32_t(ch); }   // same order as the family's channels
uint32_t channelOf(AoChannel ch) { return uint32_t(ch); }

int dmmFunctionOf(DmmFunction f)
{
    switch (f) {
    case DmmFunction::DcVoltage: return LMB_DMM_DC_VOLTS;
    case DmmFunction::AcVoltage: return LMB_DMM_AC_VOLTS;
    case DmmFunction::DcCurrent: return LMB_DMM_DC_CURRENT;
    case DmmFunction::AcCurrent: return LMB_DMM_AC_CURRENT;
    case DmmFunction::Resistance: return LMB_DMM_RESISTANCE;
    case DmmFunction::Diode: return LMB_DMM_DIODE;
    case DmmFunction::Continuity: return LMB_DMM_CONTINUITY;
    }
    return LMB_DMM_DC_VOLTS;
}

QString cText(const char* s, size_t cap) { return QString::fromUtf8(s, qsizetype(strnlen(s, cap))); }

// AI/AO ranges: ±10 V or ±2 V on AI/AO 0-1, a fixed ±2 V on the audio channels (InvalidConfig otherwise).
void checkRange(const QString& channel, bool audio, double range)
{
    if (audio) {
        if (std::abs(range - 2.0) > 1e-9)
            throw DeviceError(DeviceError::InvalidConfig, u"%1 has a fixed ±2 V range"_s.arg(channel));
        return;
    }
    if (std::abs(range - 10.0) > 1e-9 && std::abs(range - 2.0) > 1e-9)
        throw DeviceError(DeviceError::InvalidConfig, u"%1 range must be ±10 V or ±2 V (got %2 V)"_s.arg(channel).arg(range));
}

template <typename Channel>
void checkChannelList(const std::vector<Channel>& channels, const QString& kind, const QString& audioKind)
{
    if (channels.empty() || channels.size() > 2)
        throw DeviceError(DeviceError::InvalidConfig, u"An %1 task needs 1 or 2 channels"_s.arg(kind));
    if (channels.size() == 2) {
        if (channels[0] == channels[1])
            throw DeviceError(DeviceError::InvalidConfig, u"%1 is listed twice"_s.arg(toString(channels[0])));
        if (isAudio(channels[0]) != isAudio(channels[1]))
            throw DeviceError(DeviceError::InvalidConfig,
                              u"%1 and %2 channels share the converters and cannot be mixed"_s.arg(kind, audioKind));
    }
}

int msLeft(Clock::time_point deadline)
{
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    return int(std::clamp<long long>(left, 0, 1 << 30));
}

// ---- analog input ---------------------------------------------------------------------------

class LmbAiTask final : public AiTask {
public:
    LmbAiTask(std::shared_ptr<State> state, const AiConfig& config) : m_state(std::move(state)), m_config(config)
    {
        std::vector<AiChannel> channels;
        for (const auto& c : config.channels)
            channels.push_back(c.channel);
        checkChannelList(channels, u"AI"_s, u"AudioInput"_s);
        for (const auto& c : config.channels)
            checkRange(toString(c.channel), isAudio(c.channel), c.range);
        if (config.samplesPerChannel <= 0)
            throw DeviceError(DeviceError::InvalidConfig, u"samplesPerChannel must be positive"_s);
        if (m_state->aiTask.exchange(true))
            throw DeviceError(DeviceError::ResourceBusy, u"Analog input is in use by another task"_s);
        lmb_analog_input_config c = sized<lmb_analog_input_config>();
        c.channel_count = uint32_t(config.channels.size());
        for (size_t i = 0; i < config.channels.size(); ++i) {
            c.channels[i] = channelOf(config.channels[i].channel);
            c.ranges_v[i] = config.channels[i].range;
        }
        c.rate_hz = config.sampleRate;
        c.continuous = config.mode == SampleMode::Continuous;
        c.samples_per_channel = uint64_t(config.samplesPerChannel);
        const auto* ai = m_state->ai;
        const int rc = ai->configure(ai->self, &c, &m_rate);
        if (rc < 0) {
            m_state->aiTask = false;
            if (rc == LMB_ERR_BUSY)
                throw DeviceError(DeviceError::ResourceBusy, u"Analog input is in use by another task"_s);
            if (rc == LMB_ERR_INVALID_ARG)
                throw DeviceError(DeviceError::InvalidConfig, u"Invalid AI configuration (rate %1 S/s, %2 samples)"_s
                                                                  .arg(config.sampleRate)
                                                                  .arg(config.samplesPerChannel));
            raise(rc, u"AI task"_s);
        }
    }
    ~LmbAiTask() override
    {
        m_state->ai->release(m_state->ai->self);
        m_state->aiTask = false;
    }

    const AiConfig& config() const override { return m_config; }
    double sampleRate() const override { return m_rate; }
    double channelSkew() const override { return state().channel_skew_s; }
    void start() override
    {
        m_state->requireConnected();
        m_pending.clear();
        check(m_state->ai->start(m_state->ai->self), u"AI start"_s);
    }
    void stop() override { m_state->ai->stop(m_state->ai->self); }
    bool isRunning() const override { return state().running != 0; }
    int64_t available() const override { return int64_t(m_pending.size() / channels() + state().frames); }

    std::vector<std::vector<double>> read(int64_t n, int timeoutMs) override
    {
        const size_t nch = channels();
        std::vector<std::vector<double>> out(nch);
        if (n < 0) {
            n = available();
            timeoutMs = 0;
        }
        if (n == 0)
            return out;
        const size_t pendingFrames = m_pending.size() / nch;
        if (m_config.mode == SampleMode::Finite) {
            const uint64_t remaining = state().remaining + pendingFrames;
            if (uint64_t(n) > remaining)
                throw DeviceError(DeviceError::InvalidConfig, u"Requested %1 samples, only %2 remain in this acquisition"_s
                                                                  .arg(n)
                                                                  .arg(qulonglong(remaining)));
        }
        const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 0));
        const auto* ai = m_state->ai;
        std::vector<double> buffer;
        if (m_pending.size() >= size_t(n) * nch) {
            // Served from what an earlier (timed-out) read kept: still ask the facet, without waiting,
            // so an overflow or an unplug since then is reported now, not after the kept data.
            const size_t want = std::max<uint64_t>(state().frames, 1);
            buffer.resize(want * nch);
            size_t got = 0;
            const int rc = ai->read(ai->self, buffer.data(), want, 0, &got);
            m_pending.insert(m_pending.end(), buffer.begin(), buffer.begin() + ptrdiff_t(got * nch));
            if (rc == LMB_ERR_OVERFLOW) {
                m_pending.clear();
                throw DeviceError(DeviceError::Overflow, u"Acquisition overflow: samples were lost"_s);
            }
            if (rc != LMB_ERR_STATE)   // stopped: what was kept is still valid
                check(rc, u"AI read"_s);
        }
        while (m_pending.size() < size_t(n) * nch) {
            const size_t want = size_t(n) - m_pending.size() / nch;
            buffer.resize(want * nch);
            size_t got = 0;
            const int rc = ai->read(ai->self, buffer.data(), want, msLeft(deadline), &got);
            m_pending.insert(m_pending.end(), buffer.begin(), buffer.begin() + ptrdiff_t(got * nch));
            if (rc == LMB_ERR_OVERFLOW) {
                m_pending.clear();
                throw DeviceError(DeviceError::Overflow, u"Acquisition overflow: samples were lost"_s);
            }
            if (rc == LMB_ERR_STATE) {   // not started, or stopped (reset) while waiting
                // A finite acquisition that ended between the facet's "nothing yet" and "not
                // running" checks still has its last frames: read them.
                if (got == 0 && state().frames > 0)
                    continue;
                throw DeviceError(DeviceError::Generic, u"The acquisition is not running"_s);
            }
            check(rc, u"AI read"_s);
            if (got == 0 && Clock::now() >= deadline)
                throw DeviceError(DeviceError::Timeout, u"%1 samples did not arrive within %2 ms"_s.arg(n).arg(timeoutMs));
        }
        for (size_t c = 0; c < nch; ++c)
            out[c].resize(size_t(n));
        for (size_t k = 0; k < size_t(n); ++k)
            for (size_t c = 0; c < nch; ++c)
                out[c][k] = m_pending[k * nch + c];
        m_pending.erase(m_pending.begin(), m_pending.begin() + ptrdiff_t(size_t(n) * nch));
        return out;
    }

private:
    size_t channels() const { return m_config.channels.size(); }
    lmb_analog_state state() const
    {
        lmb_analog_state s = sized<lmb_analog_state>();
        m_state->ai->get_state(m_state->ai->self, &s);
        return s;
    }

    std::shared_ptr<State> m_state;
    AiConfig m_config;
    double m_rate = 0;
    std::deque<double> m_pending;   // frames read from the facet, not handed out yet (interleaved)
};

// ---- analog output --------------------------------------------------------------------------

class LmbAoTask final : public AoTask {
public:
    LmbAoTask(std::shared_ptr<State> state, const AoConfig& config) : m_state(std::move(state)), m_config(config)
    {
        std::vector<AoChannel> channels;
        for (const auto& c : config.channels)
            channels.push_back(c.channel);
        checkChannelList(channels, u"AO"_s, u"AudioOutput"_s);
        for (const auto& c : config.channels)
            checkRange(toString(c.channel), isAudio(c.channel), c.range);
        if (m_state->aoTask.exchange(true))
            throw DeviceError(DeviceError::ResourceBusy, u"Analog output is in use by another task"_s);
        lmb_analog_output_config c = sized<lmb_analog_output_config>();
        c.channel_count = uint32_t(config.channels.size());
        for (size_t i = 0; i < config.channels.size(); ++i) {
            c.channels[i] = channelOf(config.channels[i].channel);
            c.ranges_v[i] = config.channels[i].range;
        }
        c.rate_hz = config.sampleRate;
        c.continuous = config.mode == SampleMode::Continuous;
        c.regenerate = config.regenerate ? 1 : 0;
        c.buffer_frames = uint64_t(std::max(4096.0, 2.0 * config.sampleRate));   // streaming: 2 s
        const auto* ao = m_state->ao;
        const int rc = ao->configure(ao->self, &c, &m_rate);
        if (rc < 0) {
            m_state->aoTask = false;
            if (rc == LMB_ERR_BUSY)
                throw DeviceError(DeviceError::ResourceBusy, u"Analog output is in use by another task"_s);
            if (rc == LMB_ERR_INVALID_ARG)
                throw DeviceError(DeviceError::InvalidConfig, u"Invalid AO configuration (rate %1 S/s)"_s.arg(config.sampleRate));
            if (rc == LMB_ERR_UNSUPPORTED)
                throw notSupportedHere(u"This AO configuration"_s);
            raise(rc, u"AO task"_s);
        }
    }
    ~LmbAoTask() override
    {
        m_state->ao->release(m_state->ao->self);
        m_state->aoTask = false;
    }

    const AoConfig& config() const override { return m_config; }
    double sampleRate() const override { return m_rate; }

    void write(const std::vector<std::vector<double>>& data, int timeoutMs) override
    {
        const size_t nch = m_config.channels.size();
        if (data.size() != nch)
            throw DeviceError(DeviceError::InvalidConfig, u"Expected data for %1 channel(s)"_s.arg(nch));
        const size_t n = data.front().size();
        for (const auto& ch : data)
            if (ch.size() != n)
                throw DeviceError(DeviceError::InvalidConfig, u"All channels need the same number of samples"_s);
        if (n == 0)
            throw DeviceError(DeviceError::InvalidConfig, u"No samples to write"_s);
        const bool streaming = m_config.mode == SampleMode::Continuous && !m_config.regenerate;
        if (!streaming && isRunning())
            throw DeviceError(DeviceError::NotSupported,
                              m_config.regenerate ? u"A regenerated output cannot be rewritten while running (stop, write, start)"_s
                                                  : u"The output buffer cannot change while generating"_s);
        std::vector<double> frames(n * nch);
        for (size_t k = 0; k < n; ++k)
            for (size_t c = 0; c < nch; ++c)
                frames[k * nch + c] = data[c][k];
        const auto* ao = m_state->ao;
        size_t written = 0;
        const int rc = ao->write(ao->self, frames.data(), n, std::max(timeoutMs, 0), &written);
        switch (rc) {
        case LMB_OK: break;
        case LMB_ERR_INVALID_ARG:
            throw DeviceError(DeviceError::InvalidConfig, u"Output value out of range, or block larger than the buffer"_s);
        case LMB_ERR_STATE: throw DeviceError(DeviceError::NotSupported, u"The output buffer cannot change while generating"_s);
        case LMB_ERR_UNDERFLOW: throw DeviceError(DeviceError::Underflow, u"The output ran out of data (underflow)"_s);
        default: raise(rc, u"AO write"_s);
        }
        if (written < n)
            throw DeviceError(DeviceError::Timeout, u"The output buffer did not free up within %1 ms"_s.arg(timeoutMs));
    }

    void start() override
    {
        m_state->requireConnected();
        const int rc = m_state->ao->start(m_state->ao->self);
        if (rc == LMB_ERR_STATE)
            throw DeviceError(DeviceError::InvalidConfig, u"Write the output data before starting"_s);
        check(rc, u"AO start"_s);
    }
    void stop() override { m_state->ao->stop(m_state->ao->self); }
    bool isRunning() const override { return state().running != 0; }
    bool waitUntilDone(int timeoutMs) override
    {
        int done = 0;
        const int rc = m_state->ao->wait_done(m_state->ao->self, std::max(timeoutMs, 0), &done);
        if (rc == LMB_ERR_STATE || rc == LMB_ERR_TIMEOUT)
            return false;
        check(rc, u"AO generation"_s);
        return done != 0;
    }
    int64_t spaceAvailable() const override
    {
        const lmb_analog_state s = state();
        if (s.error == LMB_ERR_UNDERFLOW)
            throw DeviceError(DeviceError::Underflow, u"The output ran out of data (underflow)"_s);
        return int64_t(s.frames);
    }

private:
    lmb_analog_state state() const
    {
        lmb_analog_state s = sized<lmb_analog_state>();
        m_state->ao->get_state(m_state->ao->self, &s);
        return s;
    }

    std::shared_ptr<State> m_state;
    AoConfig m_config;
    double m_rate = 0;
};

// ---- counter --------------------------------------------------------------------------------

void reserveCounter(State& state)
{
    if (!state.ctr)
        throw DeviceError(DeviceError::NotSupported, u"This device has no counter"_s);
    if (state.ctrTask.exchange(true))
        throw DeviceError(DeviceError::ResourceBusy,
                          u"The counter or its DIO line is in use (another counter task, FREQOUT or a DIO output)"_s);
}

void checkCounterCreate(State& state, int rc, const QString& what)
{
    if (rc >= 0)
        return;
    state.ctrTask = false;
    if (rc == LMB_ERR_BUSY)
        throw DeviceError(DeviceError::ResourceBusy,
                          u"The counter or its DIO line is in use (another counter task, FREQOUT or a DIO output)"_s);
    if (rc == LMB_ERR_INVALID_ARG)
        throw DeviceError(DeviceError::InvalidConfig, u"Invalid counter configuration"_s);
    if (rc == LMB_ERR_UNSUPPORTED)
        throw notSupportedHere(what);
    raise(rc, u"Counter task"_s);
}

int measurementOf(CounterMeasurement m)
{
    switch (m) {
    case CounterMeasurement::CountEdges: return LMB_COUNTER_EDGES;
    case CounterMeasurement::Frequency: return LMB_COUNTER_FREQUENCY;
    case CounterMeasurement::Period: return LMB_COUNTER_PERIOD;
    case CounterMeasurement::PulseWidth: return LMB_COUNTER_PULSE_WIDTH;
    case CounterMeasurement::SemiPeriod: return LMB_COUNTER_SEMI_PERIOD;
    case CounterMeasurement::TwoEdgeSeparation: return LMB_COUNTER_TWO_EDGE_SEPARATION;
    case CounterMeasurement::LinearEncoder: return LMB_COUNTER_LINEAR_ENCODER;
    case CounterMeasurement::AngularEncoder: return LMB_COUNTER_ANGULAR_ENCODER;
    }
    return LMB_COUNTER_EDGES;
}

class LmbCounterInputTask final : public CounterInputTask {
public:
    LmbCounterInputTask(std::shared_ptr<State> state, const CounterInputConfig& config)
        : m_state(std::move(state)), m_config(config)
    {
        const bool encoder = config.measurement == CounterMeasurement::LinearEncoder
                             || config.measurement == CounterMeasurement::AngularEncoder;
        if (encoder && config.zIndexEnabled && config.zIndexValue != 0.0)
            throw notSupportedHere(u"A Z index value other than 0"_s);
        if (config.measurement == CounterMeasurement::LinearEncoder && !(config.distancePerPulse > 0.0))
            throw DeviceError(DeviceError::InvalidConfig, u"The distance per pulse must be positive"_s);
        if (config.measurement == CounterMeasurement::AngularEncoder && config.pulsesPerRevolution < 1)
            throw DeviceError(DeviceError::InvalidConfig, u"The pulses per revolution must be at least 1"_s);
        reserveCounter(*m_state);
        lmb_counter_input_config c = sized<lmb_counter_input_config>();
        c.measurement = measurementOf(config.measurement);
        c.falling = config.edge == Edge::Falling;
        c.second_falling = config.secondEdge == Edge::Falling;
        c.direction = config.direction == CounterInputConfig::Direction::Down       ? LMB_COUNT_DOWN
                      : config.direction == CounterInputConfig::Direction::External ? LMB_COUNT_EXTERNAL
                                                                                    : LMB_COUNT_UP;
        c.initial_count = config.initialCount;
        c.reset_input = config.resetOnDio1;
        switch (config.decoding) {
        case CounterInputConfig::Decoding::X1: c.decoding = LMB_DECODE_X1; break;
        case CounterInputConfig::Decoding::X2: c.decoding = LMB_DECODE_X2; break;
        case CounterInputConfig::Decoding::X4: c.decoding = LMB_DECODE_X4; break;
        case CounterInputConfig::Decoding::TwoPulse: c.decoding = LMB_DECODE_TWO_PULSE; break;
        }
        c.z_index = config.zIndexEnabled;
        c.pulses_per_revolution = uint32_t(std::max(config.pulsesPerRevolution, 0));
        c.distance_per_pulse = config.distancePerPulse;
        c.min_value = config.minValue;
        c.max_value = config.maxValue;
        c.buffered = config.buffered;
        c.continuous = config.mode == SampleMode::Continuous;
        c.samples = uint64_t(std::max<int64_t>(config.samplesPerChannel, 0));
        const auto* ctr = m_state->ctr;
        const QString what = config.buffered ? u"Buffered %1"_s.arg(toString(config.measurement)) : toString(config.measurement);
        checkCounterCreate(*m_state, ctr->configure_input(ctr->self, &c), what);
    }
    ~LmbCounterInputTask() override
    {
        m_state->ctr->release(m_state->ctr->self);
        m_state->ctrTask = false;
    }

    const CounterInputConfig& config() const override { return m_config; }
    uint8_t dioLinesUsed() const override
    {
        lmb_counter_state s = sized<lmb_counter_state>();
        m_state->ctr->get_state(m_state->ctr->self, &s);
        return uint8_t(s.lines);
    }
    void start() override
    {
        m_state->requireConnected();
        m_pending.clear();
        check(m_state->ctr->start(m_state->ctr->self), u"Counter start"_s);
    }
    void stop() override { m_state->ctr->stop(m_state->ctr->self); }
    bool isRunning() const override
    {
        lmb_counter_state s = sized<lmb_counter_state>();
        m_state->ctr->get_state(m_state->ctr->self, &s);
        return s.running != 0;
    }

    double readScalar(int timeoutMs) override
    {
        const auto* ctr = m_state->ctr;
        double value = 0;
        int got = 0;
        const int rc = ctr->read(ctr->self, timeoutMs < 0 ? 10000 : timeoutMs, &value, &got);
        if (rc == LMB_ERR_STATE)   // not started, or stopped (reset) while waiting
            throw DeviceError(DeviceError::Generic, u"The counter is not running"_s);
        check(rc, u"Counter read"_s);
        if (!got)
            throw DeviceError(DeviceError::Timeout, u"No complete measurement within %1 ms"_s.arg(timeoutMs));
        return value;
    }

    std::vector<double> readBuffered(int64_t n, int timeoutMs) override
    {
        const auto* ctr = m_state->ctr;
        if (!m_config.buffered)
            throw DeviceError(DeviceError::InvalidConfig, u"This counter task is not buffered (readScalar)"_s);
        if (!LMB_HAS(ctr, read_buffered))
            throw notSupportedHere(u"Buffered counter input"_s);
        const auto fetch = [&](size_t cap, int timeout) {
            std::vector<double> buffer(cap);
            size_t got = 0;
            const int rc = ctr->read_buffered(ctr->self, buffer.data(), cap, timeout, &got);
            m_pending.insert(m_pending.end(), buffer.begin(), buffer.begin() + ptrdiff_t(got));
            if (rc == LMB_ERR_OVERFLOW)
                throw DeviceError(DeviceError::Overflow, u"Counter overflow: values were lost"_s);
            if (rc == LMB_ERR_STATE && m_pending.empty())
                throw DeviceError(DeviceError::InvalidConfig, u"The counter is not running"_s);
            if (rc == LMB_ERR_UNSUPPORTED)
                throw notSupportedHere(u"Buffered counter input"_s);
            if (rc != LMB_ERR_STATE)
                check(rc, u"Counter read"_s);
            return got;
        };
        if (n < 0) {
            fetch(65536, 0);
            n = int64_t(m_pending.size());
        } else {
            const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 0));
            while (m_pending.size() < size_t(n)) {
                const size_t got = fetch(size_t(n) - m_pending.size(), msLeft(deadline));
                if (got == 0 && Clock::now() >= deadline)
                    throw DeviceError(DeviceError::Timeout, u"%1 values did not arrive within %2 ms"_s.arg(n).arg(timeoutMs));
            }
        }
        std::vector<double> out(m_pending.begin(), m_pending.begin() + ptrdiff_t(n));
        m_pending.erase(m_pending.begin(), m_pending.begin() + ptrdiff_t(n));
        return out;
    }

private:
    std::shared_ptr<State> m_state;
    CounterInputConfig m_config;
    std::deque<double> m_pending;
};

class LmbCounterOutputTask final : public CounterOutputTask {
public:
    LmbCounterOutputTask(std::shared_ptr<State> state, const PulseOutputConfig& config)
        : m_state(std::move(state)), m_config(config)
    {
        lmb_counter_info info = sized<lmb_counter_info>();
        if (m_state->ctr)
            m_state->ctr->get_info(m_state->ctr->self, &info);
        if (!(config.initialDelay >= 0.0) || config.initialDelay > info.max_initial_delay_s + 1e-12)
            throw DeviceError(DeviceError::InvalidConfig,
                              u"The initial delay must be between 0 and %1 s"_s.arg(info.max_initial_delay_s));
        reserveCounter(*m_state);
        configure(config);
    }
    ~LmbCounterOutputTask() override
    {
        m_state->ctr->release(m_state->ctr->self);
        m_state->ctrTask = false;
    }

    const PulseOutputConfig& config() const override { return m_config; }
    double actualFrequency() const override { return m_frequency; }
    double actualDutyCycle() const override { return m_duty; }
    void start() override
    {
        m_state->requireConnected();
        check(m_state->ctr->start(m_state->ctr->self), u"Pulse train start"_s);
    }
    void stop() override { m_state->ctr->stop(m_state->ctr->self); }
    bool isRunning() const override
    {
        lmb_counter_state s = sized<lmb_counter_state>();
        m_state->ctr->get_state(m_state->ctr->self, &s);
        return s.running != 0;
    }

    void update(double frequency, double dutyCycle) override
    {
        const auto* ctr = m_state->ctr;
        double hz = 0, duty = 0;
        if (ctr->coerce_pulse(ctr->self, frequency, dutyCycle, &hz, &duty) < 0)
            throw DeviceError(DeviceError::InvalidConfig, u"Invalid pulse frequency or duty cycle"_s);
        PulseOutputConfig next = m_config;
        next.frequency = frequency;
        next.dutyCycle = dutyCycle;
        const bool running = isRunning();
        if (running && m_config.mode != SampleMode::Continuous)
            throw DeviceError(DeviceError::NotSupported, u"A finite pulse train cannot change while it runs"_s);
        if (running && LMB_HAS(ctr, update_pulse)) {
            // The train switches at the next period, no glitch.
            const int rc = ctr->update_pulse(ctr->self, frequency, dutyCycle, &m_frequency, &m_duty);
            if (rc != LMB_ERR_UNSUPPORTED) {
                check(rc, u"Pulse train update"_s);
                m_config = next;
                return;
            }
        }
        // Not running (or no live update): a new task with the new timing.
        ctr->stop(ctr->self);
        configure(next);
        if (running)
            start();
    }

    bool waitUntilDone(int timeoutMs) override
    {
        int done = 0;
        const int rc = m_state->ctr->wait_done(m_state->ctr->self, std::max(timeoutMs, 0), &done);
        if (rc == LMB_ERR_STATE || rc == LMB_ERR_TIMEOUT)
            return false;
        check(rc, u"Pulse train"_s);
        return done != 0;
    }

private:
    void configure(const PulseOutputConfig& config)
    {
        lmb_pulse_config c = sized<lmb_pulse_config>();
        c.idle_high = config.idleHigh;
        c.frequency_hz = config.frequency;
        c.duty = config.dutyCycle;
        c.initial_delay_s = config.initialDelay;
        c.continuous = config.mode == SampleMode::Continuous;
        c.pulses = config.pulseCount > 0 ? uint64_t(config.pulseCount) : 0;
        const auto* ctr = m_state->ctr;
        checkCounterCreate(*m_state, ctr->configure_pulse(ctr->self, &c, &m_frequency, &m_duty), u"This pulse train"_s);
        m_state->ctrTask = true;   // checkCounterCreate clears it only on failure
        m_config = config;
    }

    std::shared_ptr<State> m_state;
    PulseOutputConfig m_config;
    double m_frequency = 0;
    double m_duty = 0;
};

}  // namespace

// ---- LmbDevice ------------------------------------------------------------------------------

LmbDevice::LmbDevice(std::shared_ptr<bench::lmb::Device> device, const QString& id, const QString& name)
    : m_state(std::make_shared<State>())
{
    using bench::lmb::Facet;
    State& s = *m_state;
    s.device = std::move(device);
    const bench::lmb::DeviceInfo li = s.device->info();
    s.info.id = id.isEmpty() ? appIdOf(li.id) : id;
    s.info.name = name.isEmpty() ? li.name : name;
    s.info.productType = u"NI myDAQ"_s;
    s.info.serialNumber = li.simulated ? QString() : li.serial;
    s.info.simulated = li.simulated;
    s.info.backend = li.simulated ? u"Simulator"_s : u"USB"_s;
    s.ai = facetOf<lmb_analog_input>(*s.device, Facet::AnalogInput);
    s.ao = facetOf<lmb_analog_output>(*s.device, Facet::AnalogOutput);
    s.dio = facetOf<lmb_digital_io>(*s.device, Facet::DigitalIO);
    s.ctr = facetOf<lmb_counter>(*s.device, Facet::Counter);
    s.fo = facetOf<lmb_frequency_output>(*s.device, Facet::FrequencyOutput);
    s.dmm = facetOf<lmb_dmm>(*s.device, Facet::Dmm);
    s.mt = facetOf<lmb_maintenance>(*s.device, Facet::Maintenance);
    if (!s.ai || !s.ao || !s.dio || !s.dmm)
        throw DeviceError(DeviceError::NotSupported,
                          u"%1 lacks the analog, digital or multimeter facets of a myDAQ"_s.arg(li.id));
}

LmbDevice::~LmbDevice() = default;

QString LmbDevice::appIdOf(const QString& familyId)
{
    if (familyId == u"sim:mydaq"_s)
        return u"sim:0"_s;
    if (familyId.startsWith(u"mydaq:@"_s))
        return u"usb:"_s + familyId.mid(7);
    if (familyId.startsWith(u"mydaq:"_s))
        return u"usb:"_s + familyId.mid(6);
    return familyId;
}

std::shared_ptr<bench::lmb::Device> LmbDevice::lmbDevice() const { return m_state->device; }

DeviceInfo LmbDevice::info() const { return m_state->info; }

bool LmbDevice::isConnected() const { return m_state->device->isConnected(); }

double LmbDevice::maxAiRate() const
{
    lmb_analog_info i = sized<lmb_analog_info>();
    m_state->ai->get_info(m_state->ai->self, &i);
    return i.max_rate_hz;
}

double LmbDevice::maxAoRate() const
{
    lmb_analog_info i = sized<lmb_analog_info>();
    m_state->ao->get_info(m_state->ao->self, &i);
    return i.max_rate_hz;
}

double LmbDevice::coerceAiRate(double requested) const
{
    double actual = requested;
    m_state->ai->coerce_rate(m_state->ai->self, requested, 1, &actual);
    return actual;
}

double LmbDevice::coerceAoRate(double requested) const
{
    double actual = requested;
    m_state->ao->coerce_rate(m_state->ao->self, requested, 1, &actual);
    return actual;
}

std::unique_ptr<AiTask> LmbDevice::createAiTask(const AiConfig& config)
{
    m_state->requireConnected();
    return std::make_unique<LmbAiTask>(m_state, config);
}

std::unique_ptr<AoTask> LmbDevice::createAoTask(const AoConfig& config)
{
    m_state->requireConnected();
    return std::make_unique<LmbAoTask>(m_state, config);
}

double LmbDevice::aiReadStatic(AiChannel channel, double range)
{
    m_state->requireConnected();
    if (isAudio(channel))
        throw DeviceError(DeviceError::NotSupported,
                          u"%1 has no on-demand reads: it needs a sample clock (use an AI task)"_s.arg(toString(channel)));
    checkRange(toString(channel), false, range);
    if (m_state->aiTask)
        throw DeviceError(DeviceError::ResourceBusy, u"Analog input is in use by a task"_s);
    double volts = 0;
    const int rc = m_state->ai->read_static(m_state->ai->self, channelOf(channel), range, &volts);
    if (rc == LMB_ERR_BUSY)
        throw DeviceError(DeviceError::ResourceBusy, u"Analog input is in use by a task"_s);
    check(rc, u"%1 read"_s.arg(toString(channel)));
    return volts;
}

void LmbDevice::aoWriteStatic(AoChannel channel, double volts)
{
    m_state->requireConnected();
    if (isAudio(channel))
        throw DeviceError(DeviceError::NotSupported,
                          u"%1 has no static writes: it needs a sample clock (use an AO task)"_s.arg(toString(channel)));
    if (!std::isfinite(volts) || std::abs(volts) > 10.0 + 1e-9)
        throw DeviceError(DeviceError::InvalidConfig, u"%1 V is outside the range of %2"_s.arg(volts).arg(toString(channel)));
    if (m_state->aoTask)
        throw DeviceError(DeviceError::ResourceBusy, u"%1 is driven by a hardware-timed task"_s.arg(toString(channel)));
    const int rc = m_state->ao->write_static(m_state->ao->self, channelOf(channel), std::clamp(volts, -10.0, 10.0));
    if (rc == LMB_ERR_BUSY)
        throw DeviceError(DeviceError::ResourceBusy, u"%1 is driven by a hardware-timed task"_s.arg(toString(channel)));
    check(rc, u"%1 write"_s.arg(toString(channel)));
}

std::vector<DmmRange> LmbDevice::dmmRanges(DmmFunction function) const
{
    std::vector<DmmRange> out;
    const auto* dmm = m_state->dmm;
    size_t total = 0;
    if (dmm->ranges(dmm->self, dmmFunctionOf(function), nullptr, 0, &total) < 0 || total == 0)
        return out;
    std::vector<lmb_dmm_range> raw(total);
    size_t got = 0;
    if (dmm->ranges(dmm->self, dmmFunctionOf(function), raw.data(), raw.size(), &got) < 0)
        return out;
    for (size_t i = 0; i < std::min(got, raw.size()); ++i)
        out.push_back({raw[i].full_scale, cText(raw[i].label, sizeof raw[i].label)});
    return out;
}

DmmReading LmbDevice::dmmRead(DmmFunction function, double rangeMax)
{
    m_state->requireConnected();
    const auto* dmm = m_state->dmm;
    lmb_dmm_reading r = sized<lmb_dmm_reading>();
    int got = 0;
    const int rc = dmm->read(dmm->self, dmmFunctionOf(function), rangeMax, 10000, &r, &got);
    if (rc == LMB_ERR_UNSUPPORTED)
        throw notSupportedHere(u"DMM %1"_s.arg(toString(function)));
    if (rc == LMB_ERR_INVALID_ARG)
        throw DeviceError(DeviceError::InvalidConfig, u"%1 is not a %2 range"_s.arg(rangeMax).arg(toString(function)));
    check(rc, u"DMM reading"_s);
    if (!got)
        throw DeviceError(DeviceError::Timeout, u"The DMM sent no reading within 10 s"_s);
    DmmReading reading;
    reading.value = r.value;
    reading.overload = r.overload != 0;
    return reading;
}

void LmbDevice::dioSetDirection(uint8_t mask, bool output)
{
    m_state->requireConnected();
    const int rc = m_state->dio->set_direction(m_state->dio->self, mask, output ? 1 : 0);
    if (rc == LMB_ERR_BUSY)
        throw DeviceError(DeviceError::ResourceBusy, u"A counter or FREQOUT uses one of these DIO lines"_s);
    check(rc, u"DIO direction"_s);
}

uint8_t LmbDevice::dioDirection() const
{
    uint32_t outputs = 0;
    m_state->dio->get_direction(m_state->dio->self, &outputs);
    return uint8_t(outputs);
}

void LmbDevice::dioWrite(uint8_t value, uint8_t mask)
{
    m_state->requireConnected();
    const int rc = m_state->dio->write(m_state->dio->self, value, mask);
    if (rc == LMB_ERR_BUSY)
        throw DeviceError(DeviceError::ResourceBusy, u"A counter or FREQOUT uses one of these DIO lines"_s);
    check(rc, u"DIO write"_s);
}

uint8_t LmbDevice::dioRead()
{
    m_state->requireConnected();
    uint32_t levels = 0;
    check(m_state->dio->read(m_state->dio->self, &levels), u"DIO read"_s);
    return uint8_t(levels);
}

std::unique_ptr<CounterInputTask> LmbDevice::createCounterInputTask(const CounterInputConfig& config)
{
    m_state->requireConnected();
    return std::make_unique<LmbCounterInputTask>(m_state, config);
}

std::unique_ptr<CounterOutputTask> LmbDevice::createCounterOutputTask(const PulseOutputConfig& config)
{
    m_state->requireConnected();
    return std::make_unique<LmbCounterOutputTask>(m_state, config);
}

double LmbDevice::coerceCounterFrequency(double requested) const
{
    double actual = requested;
    if (m_state->ctr)
        m_state->ctr->coerce_pulse(m_state->ctr->self, requested, 0.5, &actual, nullptr);
    return actual;
}

double LmbDevice::coerceFrequencyOutput(double requested) const
{
    double actual = requested;
    if (m_state->fo)
        m_state->fo->coerce(m_state->fo->self, requested, &actual);
    return actual;
}

double LmbDevice::frequencyOutputStart(double frequency)
{
    m_state->requireConnected();
    if (!m_state->fo)
        throw notSupportedHere(u"FREQOUT"_s);
    double actual = 0;
    const int rc = m_state->fo->start(m_state->fo->self, frequency, &actual);
    if (rc == LMB_ERR_BUSY)
        throw DeviceError(DeviceError::ResourceBusy, u"FREQOUT is running, or DIO 4 is in use"_s);
    if (rc == LMB_ERR_INVALID_ARG)
        throw DeviceError(DeviceError::InvalidConfig, u"%1 Hz is outside the FREQOUT range"_s.arg(frequency));
    check(rc, u"FREQOUT start"_s);
    return actual;
}

void LmbDevice::frequencyOutputStop()
{
    if (m_state->fo)
        m_state->fo->stop(m_state->fo->self);
}

bool LmbDevice::frequencyOutputRunning() const
{
    int running = 0;
    if (m_state->fo)
        m_state->fo->is_running(m_state->fo->self, &running);
    return running != 0;
}

void LmbDevice::reset()
{
    m_state->requireConnected();
    if (m_state->mt && LMB_HAS(m_state->mt, reset)) {
        check(m_state->mt->reset(m_state->mt->self), u"Device reset"_s);
        return;
    }
    // Without a Maintenance facet: the safe state by hand.
    m_state->ai->stop(m_state->ai->self);
    m_state->ao->stop(m_state->ao->self);
    if (m_state->ctr)
        m_state->ctr->stop(m_state->ctr->self);
    frequencyOutputStop();
    for (AoChannel ch : {AoChannel::AO0, AoChannel::AO1})
        m_state->ao->write_static(m_state->ao->self, channelOf(ch), 0.0);
    m_state->dio->set_direction(m_state->dio->self, 0xff, 0);
}

QStringList LmbDevice::unsupportedFeatures() const
{
    using namespace feature;
    QStringList out;
    const auto add = [&](const char* name) { out << QString::fromLatin1(name); };
    lmb_counter_info ci = sized<lmb_counter_info>();
    if (!m_state->ctr || m_state->ctr->get_info(m_state->ctr->self, &ci) < 0)
        ci.measurements = ci.options = 0;
    const auto measures = [&](int m) { return (ci.measurements >> m) & 1u; };
    const auto option = [&](uint32_t o) { return (ci.options & o) != 0; };
    if (!measures(LMB_COUNTER_PULSE_WIDTH)) add(CounterPulseWidth);
    if (!measures(LMB_COUNTER_SEMI_PERIOD)) add(CounterSemiPeriod);
    if (!measures(LMB_COUNTER_TWO_EDGE_SEPARATION)) add(CounterTwoEdgeSeparation);
    if (!measures(LMB_COUNTER_LINEAR_ENCODER)) add(CounterLinearEncoder);
    if (!measures(LMB_COUNTER_ANGULAR_ENCODER)) add(CounterAngularEncoder);
    if (!option(LMB_COUNTER_OPT_FALLING_EDGE)) add(CounterFallingEdge);
    if (!option(LMB_COUNTER_OPT_COUNT_DOWN)) add(CounterCountDown);
    if (!option(LMB_COUNTER_OPT_EXTERNAL_DIRECTION)) add(CounterExternalDirection);
    if (!option(LMB_COUNTER_OPT_INITIAL_COUNT)) add(CounterInitialCount);
    if (!option(LMB_COUNTER_OPT_RESET_INPUT)) add(CounterResetOnDio);
    if (!option(LMB_COUNTER_OPT_BUFFERED)) add(CounterBuffered);
    if (!option(LMB_COUNTER_OPT_PULSE_IDLE_HIGH)) add(PulseIdleHigh);
    if (!option(LMB_COUNTER_OPT_PULSE_INITIAL_DELAY)) add(PulseInitialDelay);
    lmb_frequency_output_info fi = sized<lmb_frequency_output_info>();
    if (!m_state->fo || m_state->fo->get_info(m_state->fo->self, &fi) < 0) {
        add(FrequencyOutput);
        add(FrequencyOutputFastTimebases);
    } else if (fi.max_hz <= 100e3 + 1.0) {   // 100 kHz / n only: no 20 MHz and 10 MHz timebases
        add(FrequencyOutputFastTimebases);
    }
    lmb_analog_channel_info ao0 = sized<lmb_analog_channel_info>();
    bool range2 = false;
    if (m_state->ao->get_channel_info(m_state->ao->self, 0, &ao0) >= 0) {
        for (uint32_t i = 0; i < std::min<uint32_t>(ao0.range_count, LMB_ANALOG_MAX_RANGES); ++i)
            range2 = range2 || std::abs(ao0.ranges_v[i] - 2.0) < 1e-9;
    }
    if (!range2)
        add(AoRange2V);
    return out;
}

SelfTestResult LmbDevice::selfTest()
{
    SelfTestResult r;
    const auto* mt = m_state->mt;
    if (mt && LMB_HAS(mt, self_test)) {
        size_t total = 0;
        std::vector<lmb_check> raw(16);
        const int rc = mt->self_test(mt->self, raw.data(), raw.size(), &total);
        if (rc < 0) {
            r.checks.push_back({u"Communication"_s, false, bench::lmb::statusMessage(rc)});
            return r;
        }
        bool talking = true;
        for (size_t i = 0; i < std::min(total, raw.size()); ++i) {
            SelfTestCheck c{cText(raw[i].name, sizeof raw[i].name), raw[i].ok != 0, cText(raw[i].detail, sizeof raw[i].detail)};
            if (c.name == u"Communication"_s && !c.ok)
                talking = false;
            r.checks.push_back(c);
        }
        if (!talking)
            return r;
    }
    const SelfTestResult base = Device::selfTest();
    r.checks.insert(r.checks.end(), base.checks.begin(), base.checks.end());
    return r;
}

CalibrationInfo LmbDevice::calibrationInfo() const
{
    CalibrationInfo info;
    const auto* mt = m_state->mt;
    if (!mt || !LMB_HAS(mt, calibration) || !isConnected())
        return info;
    lmb_calibration_info ci = sized<lmb_calibration_info>();
    size_t total = 0;
    if (mt->calibration(mt->self, &ci, nullptr, 0, &total) < 0 || !ci.available)
        return info;
    std::vector<lmb_calibration_entry> raw(total);
    size_t got = 0;
    if (total && mt->calibration(mt->self, nullptr, raw.data(), raw.size(), &got) < 0)
        return info;
    info.available = true;
    info.simulated = m_state->info.simulated;
    info.aiAoTime = ci.time_s;
    info.dmmTime = ci.dmm_time_s;
    info.userInfo = cText(ci.note, sizeof ci.note);
    info.checksumsOk = ci.checksums_ok == 1;
    info.backupMatches = ci.backup_matches == 1;
    for (size_t i = 0; i < std::min(got, raw.size()); ++i)
        info.entries.push_back({cText(raw[i].section, sizeof raw[i].section), cText(raw[i].name, sizeof raw[i].name),
                                cText(raw[i].formula, sizeof raw[i].formula), raw[i].gain, raw[i].offset});
    return info;
}

}  // namespace mydaq
