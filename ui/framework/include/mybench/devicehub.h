// DeviceHub: the one device shared by every instrument.
//
// Wraps mydaq::DeviceManager for the UI: the device list (hot-plug), the selected device
// (persisted in QSettings, never switched silently: an unplugged selection stays listed as
// "<name> (disconnected)"), its connection state and info, Device::reset(), and the simulator's
// controls. Instruments get the device with DeviceHub::instance()->device() (the framework
// passes it to their worker as WorkerContext::device()).
//
// QML: the `DeviceHub` singleton. UI thread only, except device() which is thread-safe.
#pragma once

#include <mydaq/device.h>

#include <QAbstractListModel>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <memory>
#include <mutex>

QT_BEGIN_NAMESPACE
class QQmlEngine;
class QJSEngine;
QT_END_NAMESPACE

namespace mydaq {
class SimDevice;
}

namespace mybench {

// Devices known to DeviceManager, plus the selected device while it is unplugged.
class DeviceListModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use DeviceHub.devices")
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Role {
        DeviceIdRole = Qt::UserRole + 1,
        NameRole,          // DeviceInfo::name
        DisplayNameRole,   // name, or "<name> (disconnected)"
        ProductTypeRole,
        SerialNumberRole,
        SimulatedRole,
        ConnectedRole,
    };
    Q_ENUM(Role)

    struct Entry {
        mydaq::DeviceInfo info;
        bool connected = true;
    };

    explicit DeviceListModel(QObject* parent = nullptr);

    int count() const { return int(m_entries.size()); }
    const QList<Entry>& entries() const { return m_entries; }
    void setEntries(const QList<Entry>& entries);
    Q_INVOKABLE int indexOf(const QString& deviceId) const;
    Q_INVOKABLE QString deviceIdAt(int row) const;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void countChanged();

private:
    QList<Entry> m_entries;
};

class DeviceHub : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(mybench::DeviceListModel* devices READ devices CONSTANT)
    Q_PROPERTY(QString currentId READ currentId WRITE select NOTIFY currentChanged)
    Q_PROPERTY(int currentIndex READ currentIndex NOTIFY currentChanged)
    Q_PROPERTY(ConnectionState connectionState READ connectionState NOTIFY connectionChanged)
    Q_PROPERTY(bool connected READ isConnected NOTIFY connectionChanged)   // selected, present, usable
    Q_PROPERTY(bool simulated READ isSimulated NOTIFY currentChanged)
    Q_PROPERTY(QString name READ name NOTIFY currentChanged)               // "Simulated myDAQ"
    Q_PROPERTY(QString productType READ productType NOTIFY currentChanged) // "NI myDAQ"
    Q_PROPERTY(QString serialNumber READ serialNumber NOTIFY currentChanged)
    Q_PROPERTY(bool resetting READ isResetting NOTIFY connectionChanged)
    // Device info dialog.
    Q_PROPERTY(double maxAiRate READ maxAiRate NOTIFY currentChanged)   // S/s per channel, 0 if unknown
    Q_PROPERTY(double maxAoRate READ maxAoRate NOTIFY currentChanged)
    Q_PROPERTY(QString backend READ backend NOTIFY currentChanged)      // "USB", "Simulator"
    // Windows: setUpDriver() = "Use in mybench" for kind "ni" (the mybench-usb service takes the
    // myDAQ now, even from NI software), or Set Up for kind "setup" (no service: runs
    // mybench-usb-setup.exe take with one administrator prompt). driverSetupAvailable: the tool is installed.
    Q_PROPERTY(bool driverSetupAvailable READ driverSetupAvailable CONSTANT)
    Q_PROPERTY(bool driverSetupRunning READ driverSetupRunning NOTIFY driverSetupChanged)
    // Windows: the current myDAQ is borrowed through the mybench-usb service: releaseDriver() gives
    // it to NI software now, and mybench does not take it again until setUpDriver().
    Q_PROPERTY(bool canReleaseToNi READ canReleaseToNi NOTIFY currentChanged)
    // Self-test of the current device (Device::selfTest(), read-only): running, and the last result
    // [{name, ok, detail}] (empty before the first run or after a device change).
    Q_PROPERTY(bool selfTesting READ isSelfTesting NOTIFY selfTestChanged)
    Q_PROPERTY(QVariantList selfTestChecks READ selfTestChecks NOTIFY selfTestChanged)
    // Attached myDAQs that cannot be opened: [{location, kind ("busy" | "permission" | "driver" | "setup" | "ni" | "error"),
    // label (1-3 words), hint (tooltip text), detail, helpTopic}]. Empty when all attached ones are open.
    Q_PROPERTY(QVariantList unavailable READ unavailable NOTIFY unavailableChanged)
    Q_PROPERTY(int unavailableCount READ unavailableCount NOTIFY unavailableChanged)
    // Optional features the selected device's backend does not implement (mydaq::feature names,
    // e.g. "counter.pulseWidth"); kept while the device is unplugged. Bind to it in QML so the
    // binding re-evaluates on a device change:
    //     enabled: !DeviceHub.unsupportedFeatures.includes("counter.pulseWidth")
    Q_PROPERTY(QStringList unsupportedFeatures READ unsupportedFeatures NOTIFY capabilitiesChanged)

    // Simulator controls (SimDevice "sim:0"; only when the mybench-ni plugin provides the simulator).
    Q_PROPERTY(bool simulatorAvailable READ simulatorAvailable CONSTANT)
    Q_PROPERTY(bool simulatorPlugged READ simulatorPlugged WRITE setSimulatorPlugged NOTIFY simulatorChanged)
    Q_PROPERTY(double simulatorNoiseRms READ simulatorNoiseRms WRITE setSimulatorNoiseRms NOTIFY simulatorChanged)
    Q_PROPERTY(double simulatorRcCutoff READ simulatorRcCutoff WRITE setSimulatorRcCutoff NOTIFY simulatorChanged)
    Q_PROPERTY(bool simulatorDmmOpenCircuit READ simulatorDmmOpenCircuit WRITE setSimulatorDmmOpenCircuit NOTIFY simulatorChanged)
    // Test signal of each undriven input, index = mydaq::AiChannel (AI 0, AI 1, Audio L, Audio R):
    // { waveform (mydaq::dsp::Waveform: 0 Sine, 1 Square, 2 Triangle, 3 Sawtooth, 4 DC, 5 Noise),
    //   frequency (Hz), amplitude (V peak), offset (V), dutyCycle (0..1) }.
    Q_PROPERTY(QVariantList simulatorTestSignals READ simulatorTestSignals NOTIFY simulatorChanged)
    // DMM input per mydaq::DmmFunction (DC V, AC V, DC A, AC A, Ω, diode, continuity), base units.
    Q_PROPERTY(QVariantList simulatorDmmValues READ simulatorDmmValues NOTIFY simulatorChanged)
    // Features the simulator pretends not to support (preview of a limited backend, tests).
    Q_PROPERTY(QStringList simulatorUnsupportedFeatures READ simulatorUnsupportedFeatures WRITE setSimulatorUnsupportedFeatures NOTIFY simulatorChanged)

public:
    enum ConnectionState {
        NoDevice,       // nothing selected (no device found at all)
        Connected,      // selected device present
        Disconnected,   // selected device unplugged
        Resetting,      // Device::reset() in progress
    };
    Q_ENUM(ConnectionState)

    static DeviceHub* instance();
    static DeviceHub* create(QQmlEngine*, QJSEngine*);

    // Selected device if it is present (nullptr otherwise). Thread-safe.
    mydaq::DevicePtr device() const;
    mydaq::DeviceInfo info() const;   // of the selection (also while unplugged)
    // The built-in simulator (also while "unplugged"), or nullptr.
    std::shared_ptr<mydaq::SimDevice> simulator() const { return m_simulator; }

    DeviceListModel* devices() const { return m_model; }
    QString currentId() const { return m_currentId; }
    int currentIndex() const;
    ConnectionState connectionState() const;
    bool isConnected() const { return connectionState() == Connected; }
    bool isSimulated() const { return m_currentInfo.simulated; }
    QString name() const { return m_currentInfo.name; }
    QString productType() const { return m_currentInfo.productType; }
    QString serialNumber() const { return m_currentInfo.serialNumber; }
    bool isResetting() const { return m_resetting; }
    double maxAiRate() const;
    double maxAoRate() const;
    bool driverSetupAvailable() const;
    bool driverSetupRunning() const { return m_driverSetupRunning; }
    bool canReleaseToNi() const;
    bool isSelfTesting() const { return m_selfTesting; }
    QVariantList selfTestChecks() const { return m_selfTestChecks; }
    QString backend() const;
    QVariantList unavailable() const { return m_unavailable; }
    int unavailableCount() const { return int(m_unavailable.size()); }
    QStringList unsupportedFeatures() const { return m_unsupported; }
    // Not a binding dependency by itself: in QML, prefer unsupportedFeatures.includes(...).
    Q_INVOKABLE bool supports(const QString& feature) const { return !m_unsupported.contains(feature); }
    // Tooltip for a greyed-out option: "Not supported by the USB backend yet".
    Q_INVOKABLE QString unsupportedReason(const QString& feature) const;

    bool simulatorAvailable() const { return m_simulator != nullptr; }
    bool simulatorPlugged() const;
    void setSimulatorPlugged(bool plugged);
    double simulatorNoiseRms() const;
    void setSimulatorNoiseRms(double volts);
    double simulatorRcCutoff() const;
    void setSimulatorRcCutoff(double hertz);
    bool simulatorDmmOpenCircuit() const;
    void setSimulatorDmmOpenCircuit(bool open);
    QVariantList simulatorTestSignals() const;
    // Changes the given keys of one input's test signal (others kept); values are clamped.
    Q_INVOKABLE void setSimulatorTestSignal(int channel, const QVariantMap& changes);
    QVariantList simulatorDmmValues() const;
    Q_INVOKABLE void setSimulatorDmmValue(int function, double value);
    QStringList simulatorUnsupportedFeatures() const;
    void setSimulatorUnsupportedFeatures(const QStringList& features);

public slots:
    // Selects a device by id (stops running instruments first; persisted).
    void select(const QString& deviceId);
    void selectIndex(int row);
    void rescan();
    // Stops every instrument, then runs Device::reset() off the UI thread (outputs to 0 V, DIO
    // to inputs). resetFinished() reports the result.
    void reset();
    // Windows: "Use in mybench": the mybench-usb service takes the myDAQ now, even from NI
    // software. Without the service, mybench-usb-setup.exe take/release with one UAC prompt;
    // driverSetupFinished() reports that, then the devices are rescanned.
    void setUpDriver();
    // Stops every instrument, then runs the self-test off the UI thread; selfTestFinished() reports it.
    void selfTest();
    void releaseDriver();

signals:
    void currentChanged();
    void connectionChanged();
    void simulatorChanged();
    void deviceArrived(const QString& deviceId, const QString& name);
    void deviceLost(const QString& deviceId, const QString& name);
    void resetFinished(bool ok, const QString& error);
    void capabilitiesChanged();
    void unavailableChanged();
    void driverSetupChanged();
    void selfTestChanged();
    void selfTestFinished(bool passed);
    void driverSetupFinished(bool ok, const QString& message);

private:
    explicit DeviceHub(QObject* parent = nullptr);
    void refresh();
    void setCurrent(const QString& deviceId, bool persist);
    void updateCapabilities();
    void runDriverTool(const QString& command);

    DeviceListModel* m_model;
    std::shared_ptr<mydaq::SimDevice> m_simulator;
    QString m_currentId;
    mydaq::DeviceInfo m_currentInfo;
    QStringList m_presentIds;
    QVariantList m_unavailable;
    QStringList m_unavailableLogged;   // locations already written to the event log
    bool m_resetting = false;
    bool m_driverSetupRunning = false;
    bool m_selfTesting = false;
    QVariantList m_selfTestChecks;
    QHash<QString, int> m_connectedToasts;   // device id -> its "connected - Switch" toast
    QStringList m_unsupported;
    QString m_unsupportedFor;            // device id m_unsupported was read from
    mutable std::mutex m_mutex;          // guards m_device
    mydaq::DevicePtr m_device;           // selected and present
};

}  // namespace mybench
