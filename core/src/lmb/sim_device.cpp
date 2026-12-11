// The app's side of the simulated myDAQ: the simulation controls of mydaq::SimDevice as the named
// parameters of the simulator in the mybench-ni plugin.
#include "mydaq/sim_device.h"

#include "bench/lmb.h"

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace mydaq {

namespace {

const QString kFamilyId = u"sim:mydaq"_s;

std::shared_ptr<bench::lmb::Device> openOwnSimulator()
{
    // A context of its own: a fresh simulator, independent of the DeviceManager's.
    bench::lmb::Context context(bench::lmb::Context::Plugins::Load);
    for (const bench::lmb::DeviceInfo& info : context.enumerate(bench::lmb::Listing::OnlySimulated)) {
        if (info.id == kFamilyId)
            return context.open(kFamilyId);   // the device keeps the context alive
    }
    throw DeviceError(DeviceError::NotConnected,
                      u"The simulated myDAQ needs the mybench-ni plugin (lmb-mybench-ni), which was not found"_s);
}

QString inputPrefix(AiChannel channel)
{
    switch (channel) {
    case AiChannel::AI0: return u"ai0"_s;
    case AiChannel::AI1: return u"ai1"_s;
    case AiChannel::AudioInLeft: return u"audio-left"_s;
    case AiChannel::AudioInRight: return u"audio-right"_s;
    }
    return u"ai0"_s;
}

QString dmmName(DmmFunction f)
{
    switch (f) {
    case DmmFunction::DcVoltage: return u"dc-voltage"_s;
    case DmmFunction::AcVoltage: return u"ac-voltage"_s;
    case DmmFunction::DcCurrent: return u"dc-current"_s;
    case DmmFunction::AcCurrent: return u"ac-current"_s;
    case DmmFunction::Resistance: return u"resistance"_s;
    case DmmFunction::Diode: return u"diode"_s;
    case DmmFunction::Continuity: return u"continuity"_s;
    }
    return u"dc-voltage"_s;
}

QString dioPrefix(int line)
{
    if (line < 0 || line >= kDioLines)
        throw DeviceError(DeviceError::InvalidConfig, u"There is no DIO%1"_s.arg(line));
    return u"dio%1.source."_s.arg(line);
}

bench::lmb::SimControl& control(const std::shared_ptr<bench::lmb::Device>& device)
{
    bench::lmb::SimControl* sc = device->simControl();
    if (!sc)
        throw DeviceError(DeviceError::NotSupported, u"This myDAQ is not a simulator"_s);
    return *sc;
}

}  // namespace

SimDevice::SimDevice(const QString& id, const QString& name) : LmbDevice(openOwnSimulator(), id, name) {}

SimDevice::SimDevice(std::shared_ptr<bench::lmb::Device> device, const QString& id, const QString& name)
    : LmbDevice(std::move(device), id, name)
{
}

SimDevice::~SimDevice() = default;

bool SimDevice::available()
{
    static const bool found = [] {
        try {
            bench::lmb::Context context(bench::lmb::Context::Plugins::Load);
            for (const bench::lmb::DeviceInfo& info : context.enumerate(bench::lmb::Listing::OnlySimulated)) {
                if (info.id == kFamilyId)
                    return true;
            }
        } catch (const DeviceError&) {
        }
        return false;
    }();
    return found;
}

double SimDevice::number(const QString& name) const { return control(lmbDevice()).number(name); }

void SimDevice::setNumber(const QString& name, double value) { control(lmbDevice()).setNumber(name, value); }

void SimDevice::setConnected(bool connected)
{
    if (connected == isConnected())
        return;
    if (connected)
        control(lmbDevice()).reconnect();
    else
        control(lmbDevice()).disconnect();
}

void SimDevice::setTestSignal(AiChannel channel, const SimTestSignal& signal)
{
    const QString p = inputPrefix(channel) + u".signal."_s;
    setNumber(p + u"waveform"_s, double(int(signal.waveform)));
    setNumber(p + u"frequency"_s, signal.frequency);
    setNumber(p + u"amplitude"_s, signal.amplitude);
    setNumber(p + u"offset"_s, signal.offset);
    setNumber(p + u"duty"_s, signal.dutyCycle);
    QStringList harmonics;
    for (double h : signal.harmonics)
        harmonics << QString::number(h, 'g', 17);
    control(lmbDevice()).setText(p + u"harmonics"_s, harmonics.join(u','));
}

SimTestSignal SimDevice::testSignal(AiChannel channel) const
{
    const QString p = inputPrefix(channel) + u".signal."_s;
    SimTestSignal s;
    s.waveform = dsp::Waveform(int(number(p + u"waveform"_s)));
    s.frequency = number(p + u"frequency"_s);
    s.amplitude = number(p + u"amplitude"_s);
    s.offset = number(p + u"offset"_s);
    s.dutyCycle = number(p + u"duty"_s);
    const QString harmonics = control(lmbDevice()).text(p + u"harmonics"_s);
    for (const QString& h : harmonics.split(u',', Qt::SkipEmptyParts))
        s.harmonics.push_back(h.trimmed().toDouble());
    return s;
}

void SimDevice::setNoiseRms(double volts) { setNumber(u"noise.rms"_s, std::max(0.0, volts)); }
double SimDevice::noiseRms() const { return number(u"noise.rms"_s); }

void SimDevice::setRcCutoff(double hertz)
{
    if (!(hertz > 0.0))
        throw DeviceError(DeviceError::InvalidConfig, u"The RC cutoff must be positive"_s);
    setNumber(u"rc.cutoff"_s, hertz);
}
double SimDevice::rcCutoff() const { return number(u"rc.cutoff"_s); }

void SimDevice::setChannelSkew(double seconds)
{
    if (!(seconds >= 0.0))
        throw DeviceError(DeviceError::InvalidConfig, u"The channel skew cannot be negative"_s);
    setNumber(u"ai.channel-skew"_s, seconds);
}
double SimDevice::channelSkew() const { return number(u"ai.channel-skew"_s); }

void SimDevice::setDigitalSource(int line, const SimDigitalSource& source)
{
    const QString p = dioPrefix(line);
    if (source.kind == SimDigitalSource::Kind::Clock
        && (!(source.frequency > 0.0) || !(source.dutyCycle > 0.0) || !(source.dutyCycle < 1.0)))
        throw DeviceError(DeviceError::InvalidConfig, u"A clock source needs a positive frequency and 0 < duty < 1"_s);
    // The parameters first, the kind last: the line switches once, to the complete source.
    if (source.kind == SimDigitalSource::Kind::Clock) {
        setNumber(p + u"frequency"_s, source.frequency);
        setNumber(p + u"duty"_s, source.dutyCycle);
        setNumber(p + u"delay"_s, source.delay);
    }
    setNumber(p + u"high"_s, source.high ? 1.0 : 0.0);
    setNumber(p + u"kind"_s, double(int(source.kind)));
}

SimDigitalSource SimDevice::digitalSource(int line) const
{
    const QString p = dioPrefix(line);
    SimDigitalSource s;
    s.kind = SimDigitalSource::Kind(int(number(p + u"kind"_s)));
    s.frequency = number(p + u"frequency"_s);
    s.dutyCycle = number(p + u"duty"_s);
    s.delay = number(p + u"delay"_s);
    s.high = number(p + u"high"_s) != 0.0;
    return s;
}

void SimDevice::setEncoder(const SimEncoder& encoder)
{
    if (encoder.pulsesPerRevolution < 1 || !std::isfinite(encoder.speed))
        throw DeviceError(DeviceError::InvalidConfig,
                          u"The encoder needs a finite speed and at least one pulse per revolution"_s);
    setNumber(u"encoder.pulses-per-revolution"_s, encoder.pulsesPerRevolution);
    setNumber(u"encoder.speed"_s, encoder.speed);
    setNumber(u"encoder.enabled"_s, encoder.enabled ? 1.0 : 0.0);
}

SimEncoder SimDevice::encoder() const
{
    SimEncoder e;
    e.enabled = number(u"encoder.enabled"_s) != 0.0;
    e.speed = number(u"encoder.speed"_s);
    e.pulsesPerRevolution = int(number(u"encoder.pulses-per-revolution"_s));
    return e;
}

double SimDevice::encoderPosition() const { return number(u"encoder.position"_s); }

void SimDevice::setDmmValue(DmmFunction function, double value) { setNumber(u"dmm.%1.value"_s.arg(dmmName(function)), value); }
double SimDevice::dmmValue(DmmFunction function) const { return number(u"dmm.%1.value"_s.arg(dmmName(function))); }

void SimDevice::setDmmOpenCircuit(bool open) { setNumber(u"dmm.open-circuit"_s, open ? 1.0 : 0.0); }
bool SimDevice::dmmOpenCircuit() const { return number(u"dmm.open-circuit"_s) != 0.0; }

void SimDevice::setDmmReadTime(int dcMs, int acMs)
{
    setNumber(u"dmm.read-time.dc"_s, std::max(0, dcMs));
    setNumber(u"dmm.read-time.ac"_s, std::max(0, acMs));
}

void SimDevice::setUnsupportedFeatures(const QStringList& features)
{
    control(lmbDevice()).setText(u"unsupported-features"_s, features.join(u','));
}

void SimDevice::setManualClock(bool manual) { setNumber(u"clock.manual"_s, manual ? 1.0 : 0.0); }

void SimDevice::advanceClock(double seconds)
{
    if (!(seconds >= 0.0) || number(u"clock.manual"_s) == 0.0)
        throw DeviceError(DeviceError::InvalidConfig, u"advanceClock() needs the manual clock and a non-negative step"_s);
    setNumber(u"clock.advance"_s, seconds);
}

}  // namespace mydaq
