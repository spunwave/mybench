#include "powercontroller.h"

#include <mybench/dataexport.h>
#include <mybench/lmbhub.h>
#include <mybench/units.h>

#include <bench/lmb.h>

#include <QPointer>
#include <QSettings>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

using namespace Qt::StringLiterals;
namespace lmb = bench::lmb;

namespace mybench::instruments {

namespace {

constexpr qsizetype kRecordSamples = 6'000'000;   // 60 s at 100 kS/s (48 MB), then the oldest go
constexpr quint64 kMaxGapFill = 5'000'000;        // NaN written for one gap at most
constexpr size_t kReadSamples = 8192;
constexpr int kReadTimeoutMs = 50;
constexpr int kPublishMs = 50;
const double kWindowSeconds[] = {1.0, 10.0, 60.0, 0.0};

struct RunConfig
{
    PowerController::SupplyMode mode;
    double volts;
    bool dutOn;
    bool logic;
    double dt;
};

// Brings the supply to the chosen mode and voltage. Only what differs is written (a mode change
// switches the output off, the library does that first).
void applySupply(lmb::PowerSupply& supply, PowerController::SupplyMode mode, double volts)
{
    const lmb::SupplyInfo info = supply.info();
    const bool source = mode == PowerController::Source;
    if (source && !info.hasInternal)
        throw mydaq::DeviceError(mydaq::DeviceError::NotSupported, QObject::tr("The device cannot supply the DUT"));
    const lmb::SupplyState state = supply.state();
    const lmb::SupplyMode target = source ? lmb::SupplyMode::Internal : lmb::SupplyMode::External;
    if (state.mode != target)
        supply.setMode(target);
    if (std::isnan(state.volts) || std::abs(state.volts - volts) > 1e-9 || state.mode != target)
        supply.setVoltage(volts);
}

}  // namespace

PowerController::PowerController() : InstrumentController(u"power"_s)
{
    setSupportsSingle(false);
    setUsesLmbDevice(true);
    setRequiredFacets({lmb::facetName(lmb::Facet::CurrentStream)});
    setRequiredDeviceResources({u"supply"_s, u"stream"_s});
    m_current.setMaximumCount(kRecordSamples);
    m_logic.setLaneCount(8);
    m_logic.setMaximumSpan(double(kRecordSamples) * 1e-5);
    const auto publishSummary = [this] {
        setDeviceSummary({
            QVariantMap{{u"label"_s, tr("Supply")}, {u"value"_s, m_supplyMode == Source ? tr("Source") : tr("Ammeter")}},
            QVariantMap{{u"label"_s, tr("Voltage")}, {u"value"_s, Units::format(m_voltage, u"V"_s, 3)}},
            QVariantMap{{u"label"_s, tr("DUT power")}, {u"value"_s, m_dutPower ? tr("On") : tr("Off")}},
        });
    };
    connect(this, &PowerController::supplyModeChanged, this, publishSummary);
    connect(this, &PowerController::voltageChanged, this, publishSummary);
    connect(this, &PowerController::dutPowerChanged, this, publishSummary);
    publishSummary();
    m_selectionTimer.setSingleShot(true);
    m_selectionTimer.setInterval(100);
    connect(&m_selectionTimer, &QTimer::timeout, this, &PowerController::updateShown);

    LmbHub* hub = LmbHub::instance();
    connect(hub, &LmbHub::connectionChanged, this, &PowerController::refreshDevice);
    connect(this, &InstrumentController::deviceBindingChanged, this, &PowerController::refreshDevice);
    refreshDevice();
}

void PowerController::refreshDevice()
{
    const lmb::DevicePtr dev = lmbDevice();
    const bool ready = dev && dev->isConnected();
    bool supply = false, source = false, logicLines = false;
    double lo = 0.8, hi = 5.0, step = 0;
    QString name;
    if (ready) {
        name = dev->info().name;
        logicLines = dev->logicInput() != nullptr;
        if (lmb::PowerSupply* ps = dev->powerSupply()) {
            supply = true;
            try {
                const lmb::SupplyInfo info = ps->info();
                source = info.hasInternal;
                if (info.hasInternal) {
                    lo = info.minVolts;
                    hi = info.maxVolts;
                    step = info.stepVolts;
                }
            } catch (const mydaq::DeviceError&) {
            }
        }
    }
    const bool changed = ready != m_deviceReady || name != m_deviceName || supply != m_hasSupply
                         || source != m_hasSource || logicLines != m_hasLogic || lo != m_voltageMin
                         || hi != m_voltageMax || step != m_voltageStep;
    m_deviceReady = ready;
    m_deviceName = name;
    m_hasSupply = supply;
    m_hasSource = source;
    m_hasLogic = logicLines;
    m_voltageMin = lo;
    m_voltageMax = hi;
    m_voltageStep = step;
    if (ready && supply && source && (m_voltage < lo || m_voltage > hi))
        setVoltage(std::clamp(m_voltage, lo, hi));
    if (!ready && m_dutPower) {   // the device is gone: its output is off with it
        m_dutPower = false;
        emit dutPowerChanged();
        setHoldsOutputs(false);
    }
    if (changed)
        emit deviceChanged();
}

// --- settings ---------------------------------------------------------------------------------

void PowerController::setSupplyMode(SupplyMode mode)
{
    if (m_supplyMode == mode)
        return;
    if (m_dutPower)
        setDutPower(false);   // never change the supply with the DUT connected
    m_supplyMode = mode;
    emit supplyModeChanged();
    if (isRunning())
        restart();
    else
        applyLive();
}

void PowerController::setVoltage(double volts)
{
    if (!std::isfinite(volts))
        return;
    const double clamped = std::clamp(volts, m_voltageMin, m_voltageMax);
    if (clamped != volts)
        reportInvalidInput(tr("The supply voltage is limited to %1 to %2.")
                               .arg(Units::format(m_voltageMin, u"V"_s, 3), Units::format(m_voltageMax, u"V"_s, 3)));
    if (m_voltage == clamped)
        return;
    m_voltage = clamped;
    emit voltageChanged();
    updateShown();   // the energy follows the voltage
    if (isRunning())
        restart();
    else
        applyLive();
}

void PowerController::setLogScale(bool log)
{
    if (m_logScale == log)
        return;
    m_logScale = log;
    emit logScaleChanged();
}

void PowerController::setTimeWindow(int index)
{
    index = std::clamp(index, 0, 3);
    if (m_timeWindow == index)
        return;
    m_timeWindow = index;
    emit timeWindowChanged();
}

void PowerController::setShowLogic(bool show)
{
    if (m_showLogic == show)
        return;
    m_showLogic = show;
    emit showLogicChanged();
}

void PowerController::applyLive()
{
    if (isRunning())
        return;
    const lmb::DevicePtr dev = lmbDevice();
    if (!dev || !dev->isConnected() || !dev->powerSupply())
        return;
    try {
        applySupply(*dev->powerSupply(), m_supplyMode, m_voltage);
    } catch (const mydaq::DeviceError& error) {
        reportError(describeError(error));
    }
}

void PowerController::setDutPower(bool on)
{
    if (m_dutPower == on)
        return;
    if (on) {
        const lmb::DevicePtr dev = lmbDevice();
        lmb::PowerSupply* ps = dev && dev->isConnected() ? dev->powerSupply() : nullptr;
        if (!ps) {
            reportInvalidInput(tr("No power profiler with a supply is selected."));
            emit dutPowerChanged();   // the switch falls back
            return;
        }
        try {
            if (!isRunning())
                applySupply(*ps, m_supplyMode, m_voltage);
            ps->setOutput(true);
        } catch (const mydaq::DeviceError& error) {
            reportError(describeError(error));
            emit dutPowerChanged();
            return;
        }
    } else if (const lmb::DevicePtr dev = lmbDevice(); dev && dev->powerSupply()) {
        try {
            dev->powerSupply()->setOutput(false);
        } catch (const mydaq::DeviceError& error) {
            reportError(describeError(error));   // gone or failing: the output is off anyway
        }
    }
    m_dutPower = on;
    emit dutPowerChanged();
    setHoldsOutputs(on);
}

void PowerController::applySafeState()
{
    setDutPower(false);
    setHoldsOutputs(false);
}

// --- statistics ----------------------------------------------------------------------------------

void PowerController::setStatsBasis(int basis)
{
    basis = std::clamp(basis, 0, 1);
    if (m_statsBasis == basis)
        return;
    m_statsBasis = basis;
    if (basis == 1 && !(m_selTo > m_selFrom))
        selectLatest(1.0);
    emit statsBasisChanged();
    updateShown();
}

void PowerController::setSelection(double from, double to)
{
    if (!std::isfinite(from) || !std::isfinite(to))
        return;
    if (to < from)
        std::swap(from, to);
    const double end = m_current.xMaximum();
    if (std::isfinite(end)) {
        to = std::min(to, end + m_dt);
        from = std::max(0.0, from);
    }
    if (from == m_selFrom && to == m_selTo)
        return;
    m_selFrom = from;
    m_selTo = to;
    emit selectionChanged();
    if (m_statsBasis == 1)
        m_selectionTimer.start();
}

void PowerController::selectLatest(double seconds)
{
    const double end = m_current.count() > 0 ? m_current.xMaximum() + m_dt : 0.0;
    setSelection(std::max(0.0, end - seconds), end);
}

void PowerController::updateShown()
{
    if (m_statsBasis == 0) {
        m_shown = m_run;
    } else {
        m_shown = windowStats(m_current.snapshot(), m_selFrom, m_selTo);
        m_shown.dt = m_dt;
    }
    emit statsChanged();
}

void PowerController::adoptRunStats(const CurrentStats& stats, double latest)
{
    m_run = stats;
    m_latest = latest;
    if (m_statsBasis == 0)
        updateShown();
    else if (!m_selectionTimer.isActive())
        m_selectionTimer.start();
    else
        emit statsChanged();
    if (stats.hasData())
        setKeyValue(Units::format(stats.mean(), u"A"_s, 3));
}

double PowerController::logRangeMin() const
{
    return std::isnan(m_run.minPositive) ? 1e-6 : std::pow(10.0, std::floor(std::log10(m_run.minPositive)));
}

double PowerController::logRangeMax() const
{
    const double top = std::isnan(m_run.maximum) || m_run.maximum <= 0 ? 1e-3 : m_run.maximum;
    return std::max(std::pow(10.0, std::ceil(std::log10(top))), logRangeMin() * 10);
}

void PowerController::clearRecord()
{
    if (isRunning())
        return;
    m_current.clear();
    m_logic.clear();
    m_run = CurrentStats{};
    m_run.dt = m_dt;
    m_selFrom = m_selTo = 0;
    emit selectionChanged();
    setKeyValue({});
    setHasData(false);
    updateShown();
}

bool PowerController::dutPowerConfirmed() const
{
    return QSettings().value(u"power/dutPowerConfirmed"_s, false).toBool();
}

void PowerController::confirmDutPower()
{
    if (dutPowerConfirmed())
        return;
    QSettings().setValue(u"power/dutPowerConfirmed"_s, true);
    emit dutPowerConfirmedChanged();
}

bool PowerController::saveCapture(const QUrl& file)
{
    const plot::TraceSnapshot trace = m_current.snapshot();
    if (!trace || trace->empty() || isRunning()) {
        m_fileError = isRunning() ? tr("Stop the run first.") : tr("There is no record to save.");
        return false;
    }
    try {
        lmb::Capture capture;
        capture.sampleRateHz = m_dt > 0 ? 1.0 / m_dt : 0;
        capture.startTimeMs = qQNaN();
        const size_t n = trace->size();
        capture.microamps.resize(n);
        for (size_t i = 0; i < n; ++i)
            capture.microamps[i] = float(trace->yAt(i) * 1e6);   // NaN stays NaN
        const plot::LogicSnapshot logic = m_logic.snapshot();
        if (logic && !logic->empty()) {
            capture.hasLogic = true;
            capture.logic.resize(n);
            for (size_t i = 0; i < n; ++i) {
                const double t = trace->xAt(i);
                quint8 mask = 0;
                for (int lane = 0; lane < 8 && lane < logic->laneCount; ++lane) {
                    if (logic->levelAt(lane, t))
                        mask = quint8(mask | (1u << lane));
                }
                capture.logic[i] = mask;
            }
        }
        lmb::writeCapture(file.toLocalFile(), capture);
    } catch (const mydaq::DeviceError& e) {
        m_fileError = e.message();
        return false;
    }
    m_fileError.clear();
    return true;
}

bool PowerController::openCapture(const QUrl& file)
{
    if (isRunning()) {
        m_fileError = tr("Stop the run first.");
        return false;
    }
    lmb::Capture capture;
    try {
        capture = lmb::readCapture(file.toLocalFile());
    } catch (const mydaq::DeviceError& e) {
        m_fileError = e.message();
        return false;
    }
    if (!(capture.sampleRateHz > 0) || capture.microamps.empty()) {
        m_fileError = tr("The capture has no samples.");
        return false;
    }
    m_dt = 1.0 / capture.sampleRateHz;
    setSampleRate(capture.sampleRateHz);
    m_current.setMaximumCount(std::max<qsizetype>(kRecordSamples, qsizetype(capture.microamps.size())));
    m_current.startUniform(0.0, m_dt);
    m_logic.clear();
    constexpr size_t kBlock = 65536;
    std::vector<double> chunk;
    for (size_t at = 0; at < capture.microamps.size(); at += kBlock) {
        const size_t end = std::min(capture.microamps.size(), at + kBlock);
        chunk.clear();
        for (size_t i = at; i < end; ++i)
            chunk.push_back(double(capture.microamps[i]) * 1e-6);
        m_current.appendSamples(std::span<const double>(chunk));
    }
    bool anyLogic = false;
    if (capture.hasLogic) {
        for (quint8 m : capture.logic)
            anyLogic = anyLogic || m != 0;
    }
    if (anyLogic)
        m_logic.appendSamples(0.0, m_dt, std::span<const quint8>(capture.logic));
    const double end = double(capture.microamps.size()) * m_dt;
    m_run = windowStats(m_current.snapshot(), 0.0, end);
    m_run.dt = m_dt;
    m_latest = qQNaN();
    m_selFrom = 0;
    m_selTo = end;
    emit selectionChanged();
    setHasData(m_run.hasData());
    updateShown();
    emit statsChanged();
    m_fileError.clear();
    return true;
}

void PowerController::onRestart()
{
    // A restart is the same record continuing with new supply settings: keep it.
}

// --- the run -------------------------------------------------------------------------------------

InstrumentController::WorkerFunction PowerController::createWorker()
{
    const lmb::DevicePtr dev = lmbDevice();
    if (!dev || !dev->isConnected() || !dev->currentStream())
        throw InvalidInput(tr("Select a power profiler in the Device menu."));
    const lmb::StreamInfo stream = dev->currentStream()->info();
    if (!(stream.sampleRateHz > 0))
        throw mydaq::DeviceError(mydaq::DeviceError::Generic, tr("The device reports no sample rate."));

    RunConfig cfg;
    cfg.mode = m_supplyMode;
    cfg.volts = m_voltage;
    cfg.dutOn = m_dutPower;
    cfg.logic = m_showLogic && dev->logicInput() != nullptr;
    cfg.dt = 1.0 / stream.sampleRateHz;

    // A new record (a restart for a settings change keeps the one in progress and goes on after a gap
    // the stream restart makes: the timeline of the device starts again, so it is a new record too).
    m_dt = cfg.dt;
    m_current.setMaximumCount(kRecordSamples);
    m_current.startUniform(0.0, cfg.dt);
    m_logic.clear();
    m_run = CurrentStats{};
    m_run.dt = cfg.dt;
    m_latest = qQNaN();
    m_selFrom = m_selTo = 0;
    emit selectionChanged();
    updateShown();
    setSampleRate(stream.sampleRateHz);
    setSummary(tr("%1 · %2").arg(Units::format(stream.sampleRateHz, u"S/s"_s, 3), dev->info().name));

    QPointer<PowerController> self(this);
    return [this, dev, cfg](WorkerContext& ctx) {
        lmb::CurrentStream& current = *dev->currentStream();
        lmb::LogicInput* logic = cfg.logic ? dev->logicInput() : nullptr;

        if (lmb::PowerSupply* supply = dev->powerSupply()) {
            if (cfg.mode == Source || cfg.dutOn || supply->state().mode != lmb::SupplyMode::None) {
                applySupply(*supply, cfg.mode, cfg.volts);
                if (cfg.dutOn)
                    supply->setOutput(true);
            }
        }

        struct Stopper {
            lmb::CurrentStream& current;
            lmb::LogicInput* logic;
            bool logicStarted = false;
            ~Stopper()
            {
                try {
                    if (logicStarted)
                        logic->stop();
                    current.stop();
                } catch (...) {
                }
            }
        } stopper{current, logic};

        current.start();
        if (logic) {
            logic->start();
            stopper.logicStarted = true;
        }

        CurrentStats stats;
        stats.dt = cfg.dt;
        quint64 next = 0;          // next timeline index we expect
        quint64 logicNext = 0;
        std::vector<double> chunk;
        std::vector<quint8> lanes;
        auto lastPublish = std::chrono::steady_clock::now();
        double latest = qQNaN();

        const auto publish = [&] {
            ctx.publish([this, stats, latest] { adoptRunStats(stats, latest); }, 1);
            lastPublish = std::chrono::steady_clock::now();
        };

        while (!ctx.stopRequested()) {
            const lmb::CurrentBlock block = current.read(kReadSamples, kReadTimeoutMs);
            if (!block.amps.empty()) {
                const std::vector<quint64> idx = block.indexes();
                chunk.clear();
                double blockSum = 0;
                size_t blockValid = 0;
                for (size_t k = 0; k < block.amps.size(); ++k) {
                    if (idx[k] > next) {
                        // Samples missing from the timeline: a gap in the plot, no value, no charge.
                        const quint64 lost = idx[k] - next;
                        stats.addGap(lost);
                        chunk.insert(chunk.end(), size_t(std::min(lost, kMaxGapFill)), qQNaN());
                    }
                    next = idx[k] + 1;
                    const double amps = block.amps[k];
                    if (std::isnan(amps)) {
                        stats.addInvalid();
                        chunk.push_back(qQNaN());
                    } else {
                        stats.addValid(amps);
                        chunk.push_back(amps);
                        blockSum += amps;
                        ++blockValid;
                    }
                }
                m_current.appendSamples(std::span<const double>(chunk));
                ctx.addSamples(qint64(block.amps.size()));
                if (blockValid > 0)
                    latest = blockSum / double(blockValid);
            }

            if (logic) {
                for (;;) {
                    const lmb::LogicBlock lb = logic->read(kReadSamples, 0);
                    if (lb.levels.empty())
                        break;
                    const std::vector<quint64> li = lb.indexes();
                    lanes.clear();
                    quint64 runStart = li.front();
                    for (size_t k = 0; k < lb.levels.size(); ++k) {
                        if (k > 0 && li[k] != li[k - 1] + 1) {   // a gap: the lines are unknown in it
                            m_logic.appendSamples(double(runStart) * cfg.dt, cfg.dt, std::span<const quint8>(lanes));
                            lanes.clear();
                            runStart = li[k];
                        }
                        lanes.push_back(quint8(lb.levels[k] & 0xFF));
                    }
                    if (!lanes.empty())
                        m_logic.appendSamples(double(runStart) * cfg.dt, cfg.dt, std::span<const quint8>(lanes));
                    logicNext = li.back() + 1;
                    if (lb.levels.size() < kReadSamples)
                        break;
                }
            }

            if (std::chrono::steady_clock::now() - lastPublish >= std::chrono::milliseconds(kPublishMs))
                publish();
        }
        (void)logicNext;
        publish();
        ctx.acquisitionDone();
    };
}

void PowerController::onStarted()
{
    setHasData(true);
    setDeviceStatus(tr("streaming %1").arg(Units::format(1.0 / m_dt, u"S/s"_s, 3)));
}

void PowerController::onFinished()
{
    setDeviceStatus({});
    updateShown();
}

mybench::DataTable PowerController::exportTable() const
{
    // The record as the mean of buckets of up to 100 samples (1 kS/s at the PPK2's rate): a full
    // record would be millions of rows. NaN marks a gap.
    DataTable table;
    const plot::TraceSnapshot trace = m_current.snapshot();
    std::vector<double> time, amps;
    if (trace && !trace->empty()) {
        const size_t bucket = 100;
        for (size_t i = 0; i < trace->size(); i += bucket) {
            const size_t end = std::min(trace->size(), i + bucket);
            double sum = 0;
            size_t n = 0;
            for (size_t j = i; j < end; ++j) {
                const double y = trace->yAt(j);
                if (!std::isnan(y)) {
                    sum += y;
                    ++n;
                }
            }
            time.push_back(trace->xAt(i));
            amps.push_back(n > 0 ? sum / double(n) : qQNaN());
        }
    }
    table.addColumn(tr("Time"), u"s"_s, std::move(time));
    table.addColumn(tr("Current"), u"A"_s, std::move(amps));
    table.addMetadata(tr("Supply"), m_supplyMode == Source ? tr("Source") : tr("Ammeter"));
    table.addMetadata(tr("Voltage"), Units::format(m_voltage, u"V"_s, 3));
    table.addMetadata(tr("Mean"), Units::format(m_run.mean(), u"A"_s, 4));
    table.addMetadata(tr("Charge"), formatCharge(m_run.hasData() ? m_run.charge() : qQNaN()));
    table.addMetadata(tr("Lost samples"), QString::number(m_run.lostSamples));
    return table;
}

namespace {
}

void registerPower(InstrumentRegistry& registry)
{
    registry.registerInstrument({
        .id = u"power"_s,
        .title = QObject::tr("Power Profiler"),
        .shortTitle = QObject::tr("Power"),
        .description = QObject::tr("Current over time, supply control, charge and energy"),
        .module = u"MyBench.Instruments.Power"_s,
        .icon = u"instrument-power"_s,
        .order = 70,
        .group = u"measure"_s,
        .requiredFacets = {lmb::facetName(lmb::Facet::CurrentStream)},
        .createController = [] { return new PowerController; },
    });
}

}  // namespace mybench::instruments
