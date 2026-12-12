#include "bench/lmb.h"

#include <libmybench/device.h>
#include <libmybench/facets.h>
#include <libmybench/ppk2.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMutex>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

using namespace Qt::StringLiterals;

namespace bench::lmb {

struct ContextImpl {
    lmb_context* ctx = nullptr;
    // pollEvents: the listing as of the previous call, and the devices opened here with the
    // connection state last reported.
    QMutex pollMutex;
    bool polled = false;
    QList<DeviceInfo> listed;
    struct Opened {
        std::weak_ptr<Device> device;
        DeviceInfo info;
        bool connected = true;
    };
    std::vector<Opened> opened;
    ~ContextImpl() { lmb_context_free(ctx); }
};

// --- names, errors -------------------------------------------------------------------------------

QString facetName(Facet facet)
{
    return QString::fromUtf8(lmb_facet_name(int(facet)));
}

bool facetFromName(const QString& name, Facet* out)
{
    for (int kind = 1; kind < int(LMB_FACET_KIND_END_); ++kind) {
        if (name == facetName(Facet(kind))) {
            if (out)
                *out = Facet(kind);
            return true;
        }
    }
    return false;
}

QStringList DeviceInfo::facetNames() const
{
    QStringList names;
    for (int kind = 1; kind < int(LMB_FACET_KIND_END_); ++kind) {
        if (has(Facet(kind)))
            names << facetName(Facet(kind));
    }
    return names;
}

mydaq::DeviceError::Code statusToCode(int status)
{
    using Code = mydaq::DeviceError::Code;
    switch (status) {
    case LMB_OK: return Code::Generic;
    case LMB_ERR_BUSY: return Code::ResourceBusy;
    case LMB_ERR_ACCESS: return Code::AccessDenied;
    case LMB_ERR_DISCONNECTED: return Code::NotConnected;
    case LMB_ERR_NOT_FOUND: return Code::NotConnected;
    case LMB_ERR_OVERFLOW: return Code::Overflow;
    case LMB_ERR_TIMEOUT: return Code::Timeout;
    case LMB_ERR_UNDERFLOW: return Code::Underflow;
    case LMB_ERR_IO: return Code::UsbError;
    case LMB_ERR_DRIVER: return Code::NotSupported;   // another driver has the device (lmb_list_problems)
    case LMB_ERR_FIRMWARE: return Code::NotSupported;
    case LMB_ERR_UNSUPPORTED:
    case LMB_ERR_NO_FACET: return Code::NotSupported;
    case LMB_ERR_INVALID_ARG:
    case LMB_ERR_STATE: return Code::InvalidConfig;
    default: return Code::Generic;   // ABI, no memory, duplicate registration
    }
}

QString statusMessage(int status, const QString& what)
{
    QString text = QString::fromUtf8(lmb_strerror(status));
    if (status == LMB_ERR_ACCESS)
        text += u" (check the permissions of the device: udev rule, dialout group)"_s;
    else if (status == LMB_ERR_FIRMWARE)
        text += u" (connect the device once to its maker's software to update the firmware)"_s;
    return what.isEmpty() ? text : what + u": "_s + text;
}

void check(int status, const QString& what)
{
    if (status < 0)
        throw mydaq::DeviceError(statusToCode(status), statusMessage(status, what));
}

namespace {

template <typename T>
const T* as(const void* facet)
{
    return static_cast<const T*>(facet);
}

StreamInfo toStreamInfo(const lmb_stream_info& info)
{
    return {info.sample_rate_hz, info.lines, (info.flags & LMB_STREAM_GAP_DETECTION) != 0};
}

StreamStats toStats(const lmb_stream_stats& s)
{
    return {s.delivered, s.gaps, s.lost};
}

template <typename Block>
std::vector<quint64> blockIndexes(const Block& block, size_t count)
{
    std::vector<quint64> out(count);
    quint64 index = block.firstIndex;
    for (size_t k = 0; k < count; ++k) {
        if (k > 0)
            index += 1 + ((block.flags[k] & kSampleGap) ? block.lost[k] : 0);
        out[k] = index;
    }
    return out;
}

}  // namespace

std::vector<quint64> CurrentBlock::indexes() const { return blockIndexes(*this, amps.size()); }
std::vector<quint64> LogicBlock::indexes() const { return blockIndexes(*this, levels.size()); }

// --- PowerSupply ---------------------------------------------------------------------------------

SupplyInfo PowerSupply::info() const
{
    const auto* f = as<lmb_power_supply>(m_facet);
    lmb_power_supply_info raw = LMB_SIZED(lmb_power_supply_info);
    check(f->get_info(f->self, &raw), u"power supply"_s);
    SupplyInfo out;
    out.hasExternal = (raw.modes >> LMB_SUPPLY_EXTERNAL) & 1u;
    out.hasInternal = (raw.modes >> LMB_SUPPLY_INTERNAL) & 1u;
    out.minVolts = raw.min_v;
    out.maxVolts = raw.max_v;
    out.stepVolts = raw.step_v;
    return out;
}

SupplyState PowerSupply::state() const
{
    const auto* f = as<lmb_power_supply>(m_facet);
    lmb_power_supply_state raw = LMB_SIZED(lmb_power_supply_state);
    check(f->get_state(f->self, &raw), u"power supply"_s);
    return {SupplyMode(raw.mode), raw.voltage_v, raw.output_on != 0};
}

void PowerSupply::setMode(SupplyMode mode)
{
    const auto* f = as<lmb_power_supply>(m_facet);
    check(f->set_mode(f->self, lmb_supply_mode(mode)), u"supply mode"_s);
}

double PowerSupply::setVoltage(double volts)
{
    const auto* f = as<lmb_power_supply>(m_facet);
    double applied = volts;
    check(f->set_voltage(f->self, volts, &applied), u"supply voltage"_s);
    return applied;
}

void PowerSupply::setOutput(bool on)
{
    const auto* f = as<lmb_power_supply>(m_facet);
    check(f->set_output(f->self, on ? 1 : 0), u"DUT power"_s);
}

// --- streams -------------------------------------------------------------------------------------

StreamInfo CurrentStream::info() const
{
    const auto* f = as<lmb_current_stream>(m_facet);
    lmb_stream_info raw = LMB_SIZED(lmb_stream_info);
    check(f->get_info(f->self, &raw), u"current stream"_s);
    return toStreamInfo(raw);
}

void CurrentStream::start()
{
    const auto* f = as<lmb_current_stream>(m_facet);
    check(f->start(f->self), u"start"_s);
}

void CurrentStream::stop()
{
    const auto* f = as<lmb_current_stream>(m_facet);
    check(f->stop(f->self), u"stop"_s);
}

CurrentBlock CurrentStream::read(size_t capacity, int timeoutMs)
{
    const auto* f = as<lmb_current_stream>(m_facet);
    std::vector<lmb_current_sample> raw(capacity);
    size_t got = 0;
    quint64 first = 0;
    const int rc = f->read(f->self, raw.data(), capacity, timeoutMs, &got, reinterpret_cast<uint64_t*>(&first));
    check(rc, u"read"_s);
    CurrentBlock block;
    block.firstIndex = first;
    block.amps.resize(got);
    block.flags.resize(got);
    block.lost.resize(got);
    for (size_t i = 0; i < got; ++i) {
        const bool invalid = (raw[i].flags & LMB_SAMPLE_INVALID) != 0;
        block.amps[i] = invalid ? std::nan("") : raw[i].current_a;
        block.flags[i] = raw[i].flags;
        block.lost[i] = raw[i].lost;
    }
    return block;
}

StreamStats CurrentStream::stats() const
{
    const auto* f = as<lmb_current_stream>(m_facet);
    lmb_stream_stats raw = LMB_SIZED(lmb_stream_stats);
    check(f->get_stats(f->self, &raw), u"stats"_s);
    return toStats(raw);
}

StreamInfo LogicInput::info() const
{
    const auto* f = as<lmb_logic_input>(m_facet);
    lmb_stream_info raw = LMB_SIZED(lmb_stream_info);
    check(f->get_info(f->self, &raw), u"logic input"_s);
    return toStreamInfo(raw);
}

void LogicInput::start()
{
    const auto* f = as<lmb_logic_input>(m_facet);
    check(f->start(f->self), u"start logic"_s);
}

void LogicInput::stop()
{
    const auto* f = as<lmb_logic_input>(m_facet);
    check(f->stop(f->self), u"stop logic"_s);
}

LogicBlock LogicInput::read(size_t capacity, int timeoutMs)
{
    const auto* f = as<lmb_logic_input>(m_facet);
    std::vector<lmb_logic_sample> raw(capacity);
    size_t got = 0;
    quint64 first = 0;
    check(f->read(f->self, raw.data(), capacity, timeoutMs, &got, reinterpret_cast<uint64_t*>(&first)), u"read logic"_s);
    LogicBlock block;
    block.firstIndex = first;
    block.levels.resize(got);
    block.flags.resize(got);
    block.lost.resize(got);
    for (size_t i = 0; i < got; ++i) {
        block.levels[i] = raw[i].levels;
        block.flags[i] = raw[i].flags;
        block.lost[i] = raw[i].lost;
    }
    return block;
}

StreamStats LogicInput::stats() const
{
    const auto* f = as<lmb_logic_input>(m_facet);
    lmb_stream_stats raw = LMB_SIZED(lmb_stream_stats);
    check(f->get_stats(f->self, &raw), u"logic stats"_s);
    return toStats(raw);
}

// --- SimControl ------------------------------------------------------------------------------------

namespace {
// A SimControl member this simulator may not have: NotSupported instead of a NULL call.
#define LMB_SIM_NEED(f, member, what)                                                                     \
    do {                                                                                                  \
        if (!LMB_HAS(f, member))                                                                          \
            throw mydaq::DeviceError(mydaq::DeviceError::NotSupported, u"%1: not offered by this simulator"_s.arg(what)); \
    } while (0)
}  // namespace

void SimControl::setLoad(double amps)
{
    const auto* f = as<lmb_sim_control>(m_facet);
    LMB_SIM_NEED(f, set_load, u"simulated load"_s);
    check(f->set_load(f->self, amps), u"simulated load"_s);
}

void SimControl::setLoadPulses(double baseAmps, double peakAmps, double periodSeconds, double duty)
{
    const auto* f = as<lmb_sim_control>(m_facet);
    LMB_SIM_NEED(f, set_load_pulses, u"simulated load"_s);
    check(f->set_load_pulses(f->self, baseAmps, peakAmps, periodSeconds, duty), u"simulated load"_s);
}

void SimControl::drop(quint64 samples)
{
    const auto* f = as<lmb_sim_control>(m_facet);
    LMB_SIM_NEED(f, drop, u"simulated loss"_s);
    check(f->drop(f->self, samples), u"simulated loss"_s);
}

void SimControl::disconnect()
{
    const auto* f = as<lmb_sim_control>(m_facet);
    LMB_SIM_NEED(f, disconnect, u"simulated unplug"_s);
    check(f->disconnect(f->self), u"simulated unplug"_s);
}

void SimControl::reconnect()
{
    const auto* f = as<lmb_sim_control>(m_facet);
    LMB_SIM_NEED(f, reconnect, u"simulated replug"_s);
    check(f->reconnect(f->self), u"simulated replug"_s);
}

bool SimControl::hasParameters() const
{
    const auto* f = as<lmb_sim_control>(m_facet);
    return LMB_HAS(f, parameters) && LMB_HAS(f, get_number) && LMB_HAS(f, set_number);
}

QList<SimParameter> SimControl::parameters() const
{
    const auto* f = as<lmb_sim_control>(m_facet);
    if (!LMB_HAS(f, parameters))
        return {};
    size_t total = 0;
    check(f->parameters(f->self, nullptr, 0, &total), u"simulator parameters"_s);
    std::vector<lmb_sim_parameter> raw(total);
    size_t got = total;
    if (total)
        check(f->parameters(f->self, raw.data(), raw.size(), &got), u"simulator parameters"_s);
    QList<SimParameter> out;
    for (size_t i = 0; i < std::min(got, raw.size()); ++i) {
        const lmb_sim_parameter& r = raw[i];
        const auto text = [](const char* s, size_t cap) { return QString::fromUtf8(s, qsizetype(strnlen(s, cap))); };
        SimParameter p;
        p.name = text(r.name, sizeof r.name);
        p.label = text(r.label, sizeof r.label);
        p.group = text(r.group, sizeof r.group);
        p.unit = text(r.unit, sizeof r.unit);
        p.kind = SimParameter::Kind(r.kind);
        p.readOnly = (r.flags & LMB_SIM_READ_ONLY) != 0;
        p.min = r.min;
        p.max = r.max;
        const QString choices = text(r.choices, sizeof r.choices);
        if (!choices.isEmpty())
            p.choices = choices.split(u'|');
        out.append(p);
    }
    return out;
}

double SimControl::number(const QString& name) const
{
    const auto* f = as<lmb_sim_control>(m_facet);
    LMB_SIM_NEED(f, get_number, name);
    double value = 0;
    check(f->get_number(f->self, name.toUtf8().constData(), &value), name);
    return value;
}

void SimControl::setNumber(const QString& name, double value)
{
    const auto* f = as<lmb_sim_control>(m_facet);
    LMB_SIM_NEED(f, set_number, name);
    check(f->set_number(f->self, name.toUtf8().constData(), value), name);
}

QString SimControl::text(const QString& name) const
{
    const auto* f = as<lmb_sim_control>(m_facet);
    LMB_SIM_NEED(f, get_text, name);
    std::vector<char> buffer(256);
    for (;;) {
        const int rc = f->get_text(f->self, name.toUtf8().constData(), buffer.data(), buffer.size());
        if (rc == LMB_ERR_INVALID_ARG && buffer.size() < 65536) {   // did not fit
            buffer.resize(buffer.size() * 4);
            continue;
        }
        check(rc, name);
        return QString::fromUtf8(buffer.data());
    }
}

void SimControl::setText(const QString& name, const QString& value)
{
    const auto* f = as<lmb_sim_control>(m_facet);
    LMB_SIM_NEED(f, set_text, name);
    check(f->set_text(f->self, name.toUtf8().constData(), value.toUtf8().constData()), name);
}

// --- Device, Context -----------------------------------------------------------------------------

namespace {

DeviceInfo convert(const lmb_device_info& raw)
{
    DeviceInfo info;
    info.id = QString::fromUtf8(raw.id);
    info.family = QString::fromUtf8(raw.family);
    info.name = QString::fromUtf8(raw.name);
    info.serial = QString::fromUtf8(raw.serial);
    info.transport = QString::fromUtf8(raw.transport);
    info.facets = raw.facets;
    info.simulated = raw.simulated != 0;
    return info;
}

}  // namespace

Device::Device(std::shared_ptr<ContextImpl> context, lmb_device* dev, DeviceInfo info)
    : m_context(std::move(context)), m_dev(dev), m_info(std::move(info))
{
    const void* facet = nullptr;
    if (m_info.has(Facet::PowerSupply) && lmb_device_facet(m_dev, LMB_FACET_POWER_SUPPLY, &facet) == LMB_OK) {
        m_power.emplace();
        m_power->m_facet = facet;
    }
    if (m_info.has(Facet::CurrentStream) && lmb_device_facet(m_dev, LMB_FACET_CURRENT_STREAM, &facet) == LMB_OK) {
        m_current.emplace();
        m_current->m_facet = facet;
    }
    if (m_info.has(Facet::LogicInput) && lmb_device_facet(m_dev, LMB_FACET_LOGIC_INPUT, &facet) == LMB_OK) {
        m_logic.emplace();
        m_logic->m_facet = facet;
    }
    if (m_info.has(Facet::SimControl) && lmb_device_facet(m_dev, LMB_FACET_SIM_CONTROL, &facet) == LMB_OK) {
        m_sim.emplace();
        m_sim->m_facet = facet;
    }
}

Device::~Device()
{
    lmb_device_close(m_dev);
}

bool Device::isConnected() const
{
    return lmb_device_status(m_dev) == LMB_OK;
}

const void* Device::facet(Facet kind) const
{
    const void* out = nullptr;
    if (!m_info.has(kind) || lmb_device_facet(m_dev, lmb_facet_kind(int(kind)), &out) != LMB_OK)
        return nullptr;
    return out;
}

Context::Context(Plugins plugins) : m_impl(std::make_shared<ContextImpl>())
{
    check(lmb_context_new(LMB_ABI_VERSION, &m_impl->ctx), u"libmybench"_s);
    check(lmb_register_builtin_families(m_impl->ctx), u"libmybench families"_s);
    if (plugins == Plugins::Load) {
        const QByteArray dirs = pluginDirs().toUtf8();
        // Nothing found is fine (the app then lists no device); a broken plugin is in plugins().
        (void)lmb_load_plugins(m_impl->ctx, dirs.isEmpty() ? nullptr : dirs.constData(), nullptr);
    }
}

Context::~Context() = default;

std::shared_ptr<Context> Context::shared()
{
    static const std::shared_ptr<Context> context = std::make_shared<Context>(Plugins::Load);
    return context;
}

QString Context::pluginDirs()
{
#ifdef MYBENCH_BUILD_DIR
    if (QCoreApplication::instance())
        return pluginDirOfBuild(QCoreApplication::applicationDirPath(), QStringLiteral(MYBENCH_BUILD_DIR));
#endif
    return {};
}

// The path of the build tree means nothing on another computer, where anyone may be able to create
// that folder and put a library in it: it counts only for an executable that is itself in the tree.
QString Context::pluginDirOfBuild(const QString& executableDir, const QString& buildDir)
{
    if (executableDir.isEmpty() || buildDir.isEmpty())
        return {};
    const QString exe = QDir(executableDir).canonicalPath();   // empty if it does not exist
    const QString build = QDir(buildDir).canonicalPath();
    if (exe.isEmpty() || build.isEmpty())
        return {};
    const QString relative = QDir(build).relativeFilePath(exe);
    if (relative == u".."_s || relative.startsWith(u"../"_s) || QDir::isAbsolutePath(relative))
        return {};
    const QString plugins = build + u"/plugins"_s;
    return QDir(plugins).exists() ? QDir::toNativeSeparators(plugins) : QString();
}

QList<DeviceInfo> Context::enumerate(Listing listing) const
{
    const uint32_t flags = listing == Listing::NoSimulated     ? LMB_ENUM_NO_SIMULATED
                           : listing == Listing::OnlySimulated ? LMB_ENUM_ONLY_SIMULATED
                                                               : 0u;
    size_t count = 0;
    if (lmb_enumerate(m_impl->ctx, flags, nullptr, 0, &count) < 0 || count == 0)
        return {};
    std::vector<lmb_device_info> raw(count);
    size_t listed = 0;
    if (lmb_enumerate(m_impl->ctx, flags, raw.data(), raw.size(), &listed) < 0)
        return {};
    QList<DeviceInfo> out;
    for (size_t i = 0; i < std::min(listed, raw.size()); ++i)
        out.append(convert(raw[i]));
    return out;
}

// Like lmb_poll_events, with the listing filter it lacks: a test run (MYBENCH_NO_USB) lists the
// simulators only, so no family touches the hardware.
QList<Event> Context::pollEvents(Listing listing) const
{
    const QList<DeviceInfo> now = enumerate(listing);
    QMutexLocker lock(&m_impl->pollMutex);
    QList<Event> out;
    const auto find = [](const QList<DeviceInfo>& list, const QString& id) {
        return std::find_if(list.begin(), list.end(), [&](const DeviceInfo& d) { return d.id == id; });
    };
    for (const DeviceInfo& info : m_impl->listed) {
        if (find(now, info.id) == now.end())
            out.append({Event::Left, info, true});
    }
    for (const DeviceInfo& info : now) {
        if (!m_impl->polled || find(m_impl->listed, info.id) == m_impl->listed.end())
            out.append({Event::Arrived, info, true});
    }
    m_impl->listed = now;
    m_impl->polled = true;
    auto& opened = m_impl->opened;
    for (auto it = opened.begin(); it != opened.end();) {
        const DevicePtr device = it->device.lock();
        if (!device) {
            it = opened.erase(it);
            continue;
        }
        const bool connected = device->isConnected();
        if (connected != it->connected) {
            it->connected = connected;
            out.append({Event::Status, it->info, connected});
        }
        ++it;
    }
    return out;
}

DevicePtr Context::open(const QString& id)
{
    lmb_device* dev = nullptr;
    check(lmb_device_open(m_impl->ctx, id.toUtf8().constData(), &dev), u"open %1"_s.arg(id));
    lmb_device_info raw = {};
    const int rc = lmb_device_get_info(dev, &raw);
    if (rc < 0) {
        lmb_device_close(dev);
        check(rc, u"device info"_s);
    }
    const DevicePtr device(new Device(m_impl, dev, convert(raw)));
    QMutexLocker lock(&m_impl->pollMutex);
    m_impl->opened.push_back({device, device->info(), true});
    return device;
}

QList<Problem> Context::problems() const
{
    size_t total = 0;
    if (lmb_list_problems(m_impl->ctx, nullptr, 0, &total) < 0 || total == 0)
        return {};
    std::vector<lmb_device_problem> raw(total);
    size_t got = 0;
    if (lmb_list_problems(m_impl->ctx, raw.data(), raw.size(), &got) < 0)
        return {};
    QList<Problem> out;
    const auto text = [](const char* s, size_t cap) { return QString::fromUtf8(s, qsizetype(strnlen(s, cap))); };
    for (size_t i = 0; i < std::min(got, raw.size()); ++i) {
        const lmb_device_problem& r = raw[i];
        out.append({text(r.family, sizeof r.family), text(r.where, sizeof r.where), text(r.serial, sizeof r.serial),
                    text(r.driver, sizeof r.driver), text(r.detail, sizeof r.detail), r.kind, r.os_code});
    }
    return out;
}

QList<PluginInfo> Context::plugins() const
{
    size_t total = 0;
    if (lmb_list_plugins(m_impl->ctx, nullptr, 0, &total) < 0 || total == 0)
        return {};
    std::vector<lmb_plugin_info> raw(total);
    size_t got = 0;
    if (lmb_list_plugins(m_impl->ctx, raw.data(), raw.size(), &got) < 0)
        return {};
    QList<PluginInfo> out;
    const auto text = [](const char* s, size_t cap) { return QString::fromUtf8(s, qsizetype(strnlen(s, cap))); };
    for (size_t i = 0; i < std::min(got, raw.size()); ++i) {
        const lmb_plugin_info& r = raw[i];
        out.append({text(r.name, sizeof r.name), text(r.version, sizeof r.version), text(r.licence, sizeof r.licence),
                    text(r.path, sizeof r.path), r.status, int(r.families)});
    }
    return out;
}

QList<PluginInfo> Context::failedPlugins() const
{
    const QList<PluginInfo> all = plugins();
    const auto baseName = [](const PluginInfo& p) { return QFileInfo(p.path).completeBaseName(); };
    QStringList loaded;
    for (const PluginInfo& p : all) {
        if (p.status == LMB_OK)
            loaded.append(baseName(p));
    }
    QList<PluginInfo> out;
    for (const PluginInfo& p : all) {
        // LMB_ERR_EXISTS: a second copy. Other names than lmb-* are libraries next to a plugin
        // (libusb-1.0.dll), not plugins.
        if (p.status < 0 && p.status != LMB_ERR_EXISTS && baseName(p).startsWith(u"lmb-"_s)
            && !loaded.contains(baseName(p)))
            out.append(p);
    }
    return out;
}

std::optional<PluginInfo> Context::loadedPlugin(const QString& name) const
{
    for (const PluginInfo& p : plugins()) {
        if (p.name == name && p.status == LMB_OK)
            return p;
    }
    return std::nullopt;
}

// --- .ppk2 files -----------------------------------------------------------------------------------

namespace {
constexpr size_t kFileChunk = 65536;

void checkFile(int status, const QString& what)
{
    if (status < 0)
        throw mydaq::DeviceError(mydaq::DeviceError::InvalidConfig,
                                 u"%1: %2"_s.arg(what, QString::fromUtf8(ppk2_strerror(status))));
}
}  // namespace

Capture readCapture(const QString& path)
{
    ppk2_file_reader* reader = nullptr;
    checkFile(ppk2_file_open(path.toUtf8().constData(), &reader), u"Not a PPK2 capture"_s);
    struct Closer {
        ppk2_file_reader* r;
        ~Closer() { ppk2_file_close(r); }
    } closer{reader};
    const ppk2_file_info* info = ppk2_file_get_info(reader);
    Capture capture;
    capture.sampleRateHz = info->samples_per_second;
    capture.startTimeMs = info->start_time_ms;
    capture.hasLogic = true;
    capture.microamps.reserve(size_t(info->records));
    capture.logic.reserve(size_t(info->records));
    std::vector<float> ua(kFileChunk);
    std::vector<uint16_t> states(kFileChunk);
    for (;;) {
        size_t got = 0;
        checkFile(ppk2_file_read(reader, ua.data(), states.data(), kFileChunk, &got), u"The capture is damaged"_s);
        if (got == 0)
            break;
        for (size_t i = 0; i < got; ++i) {
            capture.microamps.push_back(ua[i]);
            quint8 mask = 0;
            for (unsigned line = 0; line < 8; ++line) {
                if (ppk2_logic_state(states[i], line) == PPK2_LOGIC_HIGH)
                    mask = quint8(mask | (1u << line));
            }
            capture.logic.push_back(mask);
        }
    }
    return capture;
}

void writeCapture(const QString& path, const Capture& capture)
{
    ppk2_file_writer* writer = nullptr;
    checkFile(ppk2_file_create(path.toUtf8().constData(), capture.sampleRateHz, capture.startTimeMs, &writer),
              u"Cannot write the capture"_s);
    const size_t total = capture.microamps.size();
    std::vector<uint16_t> states(kFileChunk);
    for (size_t at = 0; at < total; at += kFileChunk) {
        const size_t n = std::min(kFileChunk, total - at);
        const uint16_t* logic = nullptr;
        if (capture.hasLogic && capture.logic.size() == total) {
            for (size_t i = 0; i < n; ++i)
                states[i] = ppk2_logic_states_from_mask(capture.logic[at + i]);
            logic = states.data();
        }
        const int rc = ppk2_file_append(writer, capture.microamps.data() + at, logic, n);
        if (rc < 0) {
            ppk2_file_abort(writer);
            checkFile(rc, u"Cannot write the capture"_s);
        }
    }
    checkFile(ppk2_file_finish(writer), u"Cannot write the capture"_s);
}

}  // namespace bench::lmb
