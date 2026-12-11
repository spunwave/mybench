// LmbHub: the devices of libmybench (PPK2 and its simulator, later more), next to the myDAQ.
//
// The second device provider of the app. DeviceHub still holds exactly one myDAQ (the old,
// monolithic mydaq::Device); this one lists what libmybench reports (lmb_poll_events, every 2 s)
// and keeps open every device somebody needs: the selected one (the Device menu's
// default) and the ones instruments are bound to (setWanted()). Instruments that need a facet
// (InstrumentDescriptor::requiredFacets) use device(id); the myDAQ instruments never see it.
// Nothing here knows a device family.
//
// QML: the `LmbHub` singleton. UI thread, except device() (thread-safe).
#pragma once

#include <bench/lmb.h>

#include <QAbstractListModel>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <memory>
#include <mutex>

QT_BEGIN_NAMESPACE
class QQmlEngine;
class QJSEngine;
QT_END_NAMESPACE

namespace mybench {

class LmbDeviceListModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use LmbHub.devices")
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Role {
        DeviceIdRole = Qt::UserRole + 1,
        NameRole,
        DisplayNameRole,   // name, or "<name> (disconnected)" for the selection while it is gone
        FamilyRole,
        SerialNumberRole,
        SimulatedRole,
        FacetsRole,        // QStringList of facet names ("current-stream")
        ConnectedRole,
    };
    Q_ENUM(Role)

    struct Entry {
        bench::lmb::DeviceInfo info;
        bool connected = true;
    };

    explicit LmbDeviceListModel(QObject* parent = nullptr);
    int count() const { return int(m_entries.size()); }
    const QList<Entry>& entries() const { return m_entries; }
    bool setEntries(const QList<Entry>& entries);   // true when something changed

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void countChanged();

private:
    QList<Entry> m_entries;
};

class LmbHub : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(mybench::LmbDeviceListModel* devices READ devices CONSTANT)
    Q_PROPERTY(bool available READ isAvailable CONSTANT)   // built with libmybench
    Q_PROPERTY(QString currentId READ currentId WRITE select NOTIFY currentChanged)
    Q_PROPERTY(bool connected READ isConnected NOTIFY connectionChanged)   // selected, present and open
    Q_PROPERTY(QString name READ name NOTIFY currentChanged)
    Q_PROPERTY(bool simulated READ isSimulated NOTIFY currentChanged)
    Q_PROPERTY(QStringList facets READ facets NOTIFY currentChanged)   // of the selected device
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)   // why the selection could not be opened

public:
    static LmbHub* instance();
    static LmbHub* create(QQmlEngine*, QJSEngine*);

    bool isAvailable() const;
    LmbDeviceListModel* devices() const { return m_model; }
    QString currentId() const { return m_currentId; }
    bool isConnected() const;
    QString name() const { return m_currentInfo.name; }
    bool isSimulated() const { return m_currentInfo.simulated; }
    QStringList facets() const { return m_currentInfo.facetNames(); }
    QString lastError() const { return m_lastError; }

    // The selected device, open (nullptr when none or lost). Thread-safe; hold the pointer for as
    // long as the device is used: the device closes when the last holder lets go.
    bench::lmb::DevicePtr device() const;
    // Any open device by id (the selected one, or one an instrument is bound to); nullptr when it is
    // not open (absent, or nobody wants it). Thread-safe.
    bench::lmb::DevicePtr device(const QString& deviceId) const;
    // Open and still present.
    bool isConnected(const QString& deviceId) const;
    // Ids of the listed, present devices that have every facet in `required`, best first: the
    // selected device, then hardware before simulators, in listing order.
    QStringList candidates(const QStringList& required) const;
    // The device a binding resolves to: `preferred` (even while it is unplugged: a binding is never
    // switched silently); with none, the Device menu's selection when it has the facets, else the
    // first candidate ("" when there is none, or when the selection was cleared on purpose).
    QString resolve(const QString& preferred, const QStringList& required) const;
    // Listed info of a device (empty id when unknown). Also for a device that is gone but was seen.
    bench::lmb::DeviceInfo infoOf(const QString& deviceId) const;
    // Keeps `deviceId` open for `owner` (an instrument id) until the next call with the same owner;
    // "" releases. The selected device is always open besides.
    void setWanted(const QString& owner, const QString& deviceId);
    // Devices that were present once and are not now (their binding survives, shown "disconnected").
    bool isPresent(const QString& deviceId) const;
    // The selected device is open and has every facet in `required` (names from bench::lmb::facetName).
    Q_INVOKABLE bool provides(const QStringList& required) const;
    // Some listed device has every facet in `required` (greys instruments out when false).
    Q_INVOKABLE bool anyProvides(const QStringList& required) const;

public slots:
    // Opens the device (closing the previous selection). "" deselects. Persisted.
    void select(const QString& deviceId);
    void rescan();

signals:
    void currentChanged();
    void connectionChanged();
    void devicesChanged();
    // An open device went away (or was deselected): the instruments bound to it must stop.
    void deviceLost(const QString& deviceId, const QString& name);
    // A device came back (it was open or bound before) or a new one appeared.
    void deviceArrived(const QString& deviceId, const QString& name);
    void lastErrorChanged();

private:
    explicit LmbHub(QObject* parent = nullptr);
    void setCurrent(const QString& deviceId, bool persist);
    bool openDevice(const QString& deviceId);
    void closeDevice(const QString& deviceId, bool lost);
    void setLastError(const QString& message);

    LmbDeviceListModel* m_model;
    QTimer m_timer;
    QString m_currentId;
    bench::lmb::DeviceInfo m_currentInfo;
    QString m_lastError;
    bool m_autoSelect = true;   // nothing was ever chosen: take the first profiler
    QHash<QString, QString> m_wanted;          // owner -> device id
    QHash<QString, bench::lmb::DeviceInfo> m_known;   // every device seen, by id
    QList<bench::lmb::DeviceInfo> m_listed;    // the library's list, kept up to date from its events
    QStringList m_present;                     // ids listed by the last scan
    bool m_scanned = false;
    mutable std::mutex m_mutex;   // guards m_devices
    QHash<QString, bench::lmb::DevicePtr> m_devices;   // open devices
#ifdef MYBENCH_HAVE_LMB
    std::shared_ptr<bench::lmb::Context> m_context;   // the app's (Context::shared())
#endif
};

}  // namespace mybench
