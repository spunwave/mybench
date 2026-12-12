// bench::lmb: the app's adapter over libmybench's device model (C ABI, facets). One generic
// wrapper for every family: it knows lmb_context / lmb_device and the facets, never a particular
// device. Failures are thrown as mydaq::DeviceError, with the mapping of docs/DEVICE-MODEL.md in
// libmybench (statusToCode).
//
// Threading follows the library: a Context loads its plugins in its constructor and is thread-safe
// afterwards; a Device may be used from several threads, but each facet from one thread at a time.
// The app has one Context (Context::shared()): the device manager (myDAQ) and the LmbHub (PPK2) use
// it, and every device of the app comes from a plugin loaded there.
// Closing: a Device closes (DUT off, streams stopped) when its last shared_ptr goes away, so
// stop and join readers first.
#pragma once

#include <mydaq/device.h>

#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

struct lmb_device;

namespace bench::lmb {

// Facet kinds, values equal to libmybench's lmb_facet_kind.
enum class Facet {
    PowerSupply = 1,
    CurrentStream = 2,
    LogicInput = 3,
    AnalogInput = 4,
    AnalogOutput = 5,
    DigitalIO = 6,
    SimControl = 7,
    Counter = 8,
    FrequencyOutput = 9,
    Dmm = 10,
    Maintenance = 11,
};
// "current-stream", "power-supply", ... (libmybench's names).
QString facetName(Facet facet);
// The facet of a name from facetName(), or std::nullopt-like: returns false when unknown.
bool facetFromName(const QString& name, Facet* out);

// What enumeration reports (lmb_device_info).
struct DeviceInfo {
    QString id;          // "ppk2:ABC123", "sim:ppk2"
    QString family;      // "ppk2"
    QString name;
    QString serial;
    QString transport;   // "usb-serial", "sim", ...
    quint32 facets = 0;  // bit (1 << Facet)
    bool simulated = false;

    bool has(Facet facet) const { return (facets >> unsigned(facet)) & 1u; }
    QStringList facetNames() const;
    bool operator==(const DeviceInfo& o) const
    {
        return id == o.id && name == o.name && serial == o.serial && facets == o.facets && simulated == o.simulated;
    }
};

// lmb_status -> the app's error code (pure, testable).
mydaq::DeviceError::Code statusToCode(int status);
// "<what>: <library text>" with a hint for access problems.
QString statusMessage(int status, const QString& what = {});
// Throws mydaq::DeviceError when status < 0.
void check(int status, const QString& what = {});

// --- facets (views owned by the Device) ---------------------------------------------------------

enum class SupplyMode { None = 0, External = 1, Internal = 2 };   // External: ammeter, Internal: source

struct SupplyInfo {
    bool hasExternal = false;
    bool hasInternal = false;
    double minVolts = 0;
    double maxVolts = 0;
    double stepVolts = 0;   // 0: continuous or unknown
};
struct SupplyState {
    SupplyMode mode = SupplyMode::None;
    double volts = 0;       // NaN before a voltage was set
    bool outputOn = false;
};

class PowerSupply {
public:
    SupplyInfo info() const;
    SupplyState state() const;
    void setMode(SupplyMode mode);                 // switches the output off first
    double setVoltage(double volts);               // returns the applied value
    void setOutput(bool on);
private:
    friend class Device;
    const void* m_facet = nullptr;
};

struct StreamInfo {
    double sampleRateHz = 0;
    unsigned lines = 0;           // logic lines (LogicInput)
    bool gapDetection = false;
};
struct StreamStats {
    quint64 delivered = 0;
    quint64 gaps = 0;
    quint64 lost = 0;
};

// One pull read. Sample k is at timeline index index(k): firstIndex for k = 0, then +1 per sample,
// plus `lost` after a sample flagged Gap (the library skips the lost indexes).
struct CurrentBlock {
    quint64 firstIndex = 0;
    std::vector<double> amps;        // NaN where the value is invalid
    std::vector<quint32> flags;      // kSampleGap | kSampleInvalid
    std::vector<quint32> lost;       // with kSampleGap
    // Timeline index of every sample (accounts for the lost ones), size() = amps.size().
    std::vector<quint64> indexes() const;
};
struct LogicBlock {
    quint64 firstIndex = 0;
    std::vector<quint32> levels;     // bit n = line n high
    std::vector<quint32> flags;
    std::vector<quint32> lost;
    std::vector<quint64> indexes() const;
};
inline constexpr quint32 kSampleGap = 0x1;
inline constexpr quint32 kSampleInvalid = 0x2;

class CurrentStream {
public:
    StreamInfo info() const;
    void start();
    void stop();   // idempotent
    // Up to `capacity` samples, waiting up to timeoutMs for the first. An empty block is a timeout.
    CurrentBlock read(size_t capacity, int timeoutMs);
    StreamStats stats() const;
private:
    friend class Device;
    const void* m_facet = nullptr;
};

class LogicInput {
public:
    StreamInfo info() const;
    void start();
    void stop();
    LogicBlock read(size_t capacity, int timeoutMs);
    StreamStats stats() const;
private:
    friend class Device;
    const void* m_facet = nullptr;
};

// A named knob of a simulator (lmb_sim_parameter): test signals, readings, wiring, a manual clock.
struct SimParameter {
    enum Kind { Number = 1, Bool = 2, Choice = 3, Text = 4, Action = 5 };
    QString name;     // stable key, "ai0.signal.frequency"
    QString label;
    QString group;
    QString unit;
    Kind kind = Number;
    bool readOnly = false;
    double min = 0;   // Number: range (min > max: unbounded)
    double max = 0;
    QStringList choices;   // Choice: the names, a value is an index
};

// Drives a simulated device (hardware never has it): tests, demos, the Simulator pane. Members a
// simulator does not have throw NotSupported.
class SimControl {
public:
    void setLoad(double amps);   // constant current of the simulated DUT
    void setLoadPulses(double baseAmps, double peakAmps, double periodSeconds, double duty);
    void drop(quint64 samples);  // lose samples on the simulated wire: the stream shows a gap
    void disconnect();           // every later call fails with NotConnected
    void reconnect();            // the same open device works again

    // Named parameters (libmybench 0.3): what this simulator offers, and their values.
    bool hasParameters() const;
    QList<SimParameter> parameters() const;
    double number(const QString& name) const;              // Number, Bool, Choice
    void setNumber(const QString& name, double value);     // also runs an Action (value: its argument)
    QString text(const QString& name) const;
    void setText(const QString& name, const QString& value);
private:
    friend class Device;
    const void* m_facet = nullptr;
};

struct ContextImpl;

class Device {
public:
    ~Device();   // lmb_device_close: DUT off, streams stopped
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    DeviceInfo info() const { return m_info; }
    // false once the device went away (every call then throws NotConnected).
    bool isConnected() const;

    // Facets, nullptr when the device does not have them. Owned by the Device.
    PowerSupply* powerSupply() { return m_power ? &*m_power : nullptr; }
    CurrentStream* currentStream() { return m_current ? &*m_current : nullptr; }
    LogicInput* logicInput() { return m_logic ? &*m_logic : nullptr; }
    SimControl* simControl() { return m_sim ? &*m_sim : nullptr; }   // simulated devices only

    // The raw vtable of a facet (const lmb_analog_input * and so on, facets.h), nullptr when the
    // device does not have it: for adapters that wrap facets this class has no wrapper for
    // (mydaq::LmbDevice). Valid as long as this Device.
    const void* facet(Facet kind) const;

private:
    friend class Context;
    Device(std::shared_ptr<ContextImpl> context, lmb_device* dev, DeviceInfo info);

    std::shared_ptr<ContextImpl> m_context;   // outlives the device
    lmb_device* m_dev = nullptr;
    DeviceInfo m_info;
    std::optional<PowerSupply> m_power;
    std::optional<CurrentStream> m_current;
    std::optional<LogicInput> m_logic;
    std::optional<SimControl> m_sim;
};
using DevicePtr = std::shared_ptr<Device>;

// What lmb_poll_events reports.
struct Event {
    enum Type { Arrived = 1, Left = 2, Status = 3 };
    Type type = Arrived;
    DeviceInfo info;
    bool connected = true;   // Status: the open device answers again (false: it went away)
};

// A plugin the context tried (lmb_plugin_info).
struct PluginInfo {
    QString name;      // "mybench-ni", "ppk2"
    QString version;
    QString licence;
    QString path;
    int status = 0;    // lmb_status: 0 loaded, else why not (statusMessage)
    int families = 0;
};

// A device that is present but unusable (lmb_device_problem).
struct Problem {
    enum Kind { Other = 1, NoDriver = 2, VendorDriver = 3, OtherDriver = 4, Access = 5, Busy = 6 };
    QString family;
    QString where;     // Windows device instance id, USB location...
    QString serial;
    QString driver;
    QString detail;
    int kind = Other;  // Kind; an unknown value is something newer
    quint32 osCode = 0;
};

// Which devices a listing includes.
enum class Listing { All, NoSimulated, OnlySimulated };

class Context {
public:
    enum class Plugins { Load, None };
    // Registers the families built into libmybench and, with Plugins::Load, loads the plugins
    // (pluginDirs() first, then libmybench's own search: LMB_PLUGIN_PATH, next to the executable,
    // the user's folder). Throws mydaq::DeviceError (Generic) on an ABI mismatch.
    explicit Context(Plugins plugins = Plugins::Load);
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    // The app's context, made on first use (thread-safe) and never destroyed.
    static std::shared_ptr<Context> shared();
    // Folders searched before libmybench's own ones, in libmybench's separator syntax: the build
    // tree's plugins when the running executable is in that build tree (a build run in place, its
    // tests). Empty for any other executable (an installed app) and without a QCoreApplication.
    static QString pluginDirs();
    // The plugins folder of the build tree `buildDir` for an executable in `executableDir`, or empty
    // when that executable is not inside the tree.
    static QString pluginDirOfBuild(const QString& executableDir, const QString& buildDir);

    // Devices present now. A family that cannot list is skipped.
    QList<DeviceInfo> enumerate(Listing listing = Listing::All) const;
    QList<DeviceInfo> enumerate(bool noSimulated) const { return enumerate(noSimulated ? Listing::NoSimulated : Listing::All); }
    // Changes since the previous call, oldest first (the first call: every device listed as Arrived),
    // and a Status event for a device opened here whose connection changed. One caller per context:
    // the previous listing is kept here.
    QList<Event> pollEvents(Listing listing = Listing::All) const;
    // Throws DeviceError: ResourceBusy (open here or elsewhere), AccessDenied, NotConnected (unknown id)...
    DevicePtr open(const QString& id);
    // Attached devices that cannot be used (no driver, another driver, no permission...).
    QList<Problem> problems() const;
    // The plugins tried, loaded or not.
    QList<PluginInfo> plugins() const;
    // Plugin files (lmb-*) that were found but could not be used, with the reason in `status`. Not
    // those of which another copy did load.
    QList<PluginInfo> failedPlugins() const;
    // The loaded plugin of this name ("mybench-ni", "ppk2"), or nullopt.
    std::optional<PluginInfo> loadedPlugin(const QString& name) const;

private:
    std::shared_ptr<ContextImpl> m_impl;
};

// --- .ppk2 capture files (libmybench's file reader and writer) ------------------------------------------

// A capture: one record per sample, current in microamperes (NaN where samples were lost) and the
// eight logic lines (bit n = line n high; `hasLogic` false: the file carries none).
struct Capture {
    double sampleRateHz = 0;
    double startTimeMs = 0;   // Unix epoch in ms, NaN when the file has none
    bool hasLogic = false;
    std::vector<float> microamps;
    std::vector<quint8> logic;   // size() == microamps.size() when hasLogic
};
// Throws mydaq::DeviceError (InvalidConfig) with a sentence for the user when the file is not a .ppk2.
Capture readCapture(const QString& path);
// Writes `path` ("<path>.part" while writing). Throws mydaq::DeviceError on failure. `logic` may be
// empty (the lines are then marked missing); NaN currents are written as they are.
void writeCapture(const QString& path, const Capture& capture);

}  // namespace bench::lmb
