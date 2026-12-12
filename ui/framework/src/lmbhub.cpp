#include "mybench/lmbhub.h"

#include "mybench/eventlog.h"
#include "mybench/notifications.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJSEngine>
#include <QSettings>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace mybench {

namespace {
const QString kCurrentKey = u"lmb/current"_s;
constexpr int kPollMs = 2000;
}  // namespace

// --- LmbDeviceListModel --------------------------------------------------------------------------

LmbDeviceListModel::LmbDeviceListModel(QObject* parent) : QAbstractListModel(parent) {}

bool LmbDeviceListModel::setEntries(const QList<Entry>& entries)
{
    bool sameShape = entries.size() == m_entries.size();
    for (qsizetype i = 0; sameShape && i < entries.size(); ++i)
        sameShape = entries[i].info.id == m_entries[i].info.id;
    if (sameShape) {
        bool changed = false;
        for (qsizetype i = 0; i < entries.size() && !changed; ++i)
            changed = !(entries[i].info == m_entries[i].info) || entries[i].connected != m_entries[i].connected;
        m_entries = entries;
        if (changed && !m_entries.isEmpty())
            emit dataChanged(index(0), index(int(m_entries.size()) - 1));
        return changed;
    }
    beginResetModel();
    m_entries = entries;
    endResetModel();
    emit countChanged();
    return true;
}

int LmbDeviceListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_entries.size());
}

QVariant LmbDeviceListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    const Entry& e = m_entries.at(index.row());
    switch (role) {
    case DeviceIdRole: return e.info.id;
    case NameRole: return e.info.name;
    case DisplayNameRole: return e.connected ? e.info.name : tr("%1 (disconnected)").arg(e.info.name);
    case FamilyRole: return e.info.family;
    case SerialNumberRole: return e.info.serial;
    case SimulatedRole: return e.info.simulated;
    case FacetsRole: return e.info.facetNames();
    case ConnectedRole: return e.connected;
    default: return {};
    }
}

QHash<int, QByteArray> LmbDeviceListModel::roleNames() const
{
    return {
        {DeviceIdRole, "deviceId"}, {NameRole, "name"}, {DisplayNameRole, "displayName"},
        {FamilyRole, "family"}, {SerialNumberRole, "serialNumber"}, {SimulatedRole, "simulated"},
        {FacetsRole, "facets"}, {ConnectedRole, "connected"},
    };
}

// --- LmbHub --------------------------------------------------------------------------------------

LmbHub::LmbHub(QObject* parent) : QObject(parent), m_model(new LmbDeviceListModel(this))
{
#ifdef MYBENCH_HAVE_LMB
    if (qEnvironmentVariableIntValue("MYBENCH_NO_LMB") == 0) {
        try {
            m_context = bench::lmb::Context::shared();
            // A plugin that does not load takes its devices with it, simulators included: say so.
            for (const bench::lmb::PluginInfo& p : m_context->failedPlugins()) {
                QString details = QDir::toNativeSeparators(p.path) + u": "_s + bench::lmb::statusMessage(p.status);
                if (bench::lmb::statusToCode(p.status) == mydaq::DeviceError::UsbError)   // LMB_ERR_IO: the system refused it
                    details += u' ' + tr("(a library it needs may be missing)");
                EventLog::log(EventLog::Error, u"device"_s,
                              tr("The device plugin %1 could not be loaded: its devices are missing")
                                  .arg(QFileInfo(p.path).completeBaseName()), details);
            }
        } catch (const mydaq::DeviceError& error) {
            EventLog::log(EventLog::Error, u"libmybench"_s, error.message());
        }
    }
#endif
    if (!isAvailable())
        return;
    // The DUT must not stay powered after the app: close the open device at exit.
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        const QStringList ids = [this] { std::lock_guard lock(m_mutex); return m_devices.keys(); }();
        for (const QString& id : ids)
            closeDevice(id, false);
    });
    m_timer.setInterval(kPollMs);
    connect(&m_timer, &QTimer::timeout, this, &LmbHub::rescan);
    m_timer.start();
    m_currentId = QSettings().value(kCurrentKey).toString();
    m_autoSelect = !QSettings().contains(kCurrentKey);   // a stored choice, even "none", is respected
    rescan();
}

LmbHub* LmbHub::instance()
{
    static LmbHub* const hub = new LmbHub;
    return hub;
}

LmbHub* LmbHub::create(QQmlEngine*, QJSEngine*)
{
    LmbHub* hub = instance();
    QJSEngine::setObjectOwnership(hub, QJSEngine::CppOwnership);
    return hub;
}

bool LmbHub::isAvailable() const
{
#ifdef MYBENCH_HAVE_LMB
    return m_context != nullptr;
#else
    return false;
#endif
}

bench::lmb::DevicePtr LmbHub::device() const
{
    return device(m_currentId);
}

bench::lmb::DevicePtr LmbHub::device(const QString& deviceId) const
{
    std::lock_guard lock(m_mutex);
    return m_devices.value(deviceId);
}

bool LmbHub::isConnected() const
{
    return isConnected(m_currentId);
}

bool LmbHub::isConnected(const QString& deviceId) const
{
    const bench::lmb::DevicePtr dev = device(deviceId);
    return dev && dev->isConnected();
}

bool LmbHub::isPresent(const QString& deviceId) const
{
    return m_present.contains(deviceId);
}

bench::lmb::DeviceInfo LmbHub::infoOf(const QString& deviceId) const
{
    return m_known.value(deviceId);
}

namespace {
bool hasAll(const bench::lmb::DeviceInfo& info, const QStringList& required)
{
    const QStringList have = info.facetNames();
    for (const QString& name : required) {
        if (!have.contains(name))
            return false;
    }
    return true;
}
}  // namespace

bool LmbHub::provides(const QStringList& required) const
{
    const bench::lmb::DevicePtr dev = device();
    return dev && dev->isConnected() && hasAll(dev->info(), required);
}

bool LmbHub::anyProvides(const QStringList& required) const
{
    for (const auto& entry : m_model->entries()) {
        if (entry.connected && hasAll(entry.info, required))
            return true;
    }
    return false;
}

QStringList LmbHub::candidates(const QStringList& required) const
{
    QStringList ids;
    const auto& entries = m_model->entries();
    // The selected device first, then hardware, then simulators.
    for (int pass = 0; pass < 3; ++pass) {
        for (const auto& entry : entries) {
            if (!entry.connected || !hasAll(entry.info, required) || ids.contains(entry.info.id))
                continue;
            const bool selected = entry.info.id == m_currentId;
            if ((pass == 0 && selected) || (pass == 1 && !entry.info.simulated) || pass == 2)
                ids.append(entry.info.id);
        }
    }
    return ids;
}

QString LmbHub::resolve(const QString& preferred, const QStringList& required) const
{
    const QStringList list = candidates(required);
    if (!preferred.isEmpty())
        return preferred;   // an explicit binding stays, also while its device is gone
    if (!m_currentId.isEmpty() && m_known.contains(m_currentId) && hasAll(m_known.value(m_currentId), required))
        return m_currentId;   // the Device menu's choice (also while unplugged: never switched silently)
    if (m_currentId.isEmpty() && !m_autoSelect)
        return {};   // the selection was cleared on purpose
    return list.isEmpty() ? QString() : list.first();
}

void LmbHub::setWanted(const QString& owner, const QString& deviceId)
{
    if (deviceId.isEmpty()) {
        if (m_wanted.remove(owner) == 0)
            return;
    } else {
        if (m_wanted.value(owner) == deviceId)
            return;
        m_wanted.insert(owner, deviceId);
    }
    if (isAvailable() && m_scanned)
        rescan();
}

void LmbHub::setLastError(const QString& message)
{
    if (m_lastError == message)
        return;
    m_lastError = message;
    emit lastErrorChanged();
}

void LmbHub::rescan()
{
#ifdef MYBENCH_HAVE_LMB
    if (!m_context)
        return;
    // The library reports what changed (arrived, left, an open device went away) since the last poll.
    // The myDAQs (family "mydaq") are the DeviceManager's. MYBENCH_NO_USB (tests): simulators only,
    // no family touches the hardware.
    static const bench::lmb::Listing listing = qEnvironmentVariableIntValue("MYBENCH_NO_USB") != 0
                                                   ? bench::lmb::Listing::OnlySimulated
                                                   : bench::lmb::Listing::All;
    for (const bench::lmb::Event& event : m_context->pollEvents(listing)) {
        if (event.info.family == u"mydaq"_s)
            continue;
        const int at = int(std::find_if(m_listed.begin(), m_listed.end(),
                                        [&](const bench::lmb::DeviceInfo& d) { return d.id == event.info.id; })
                           - m_listed.begin());
        const bool listed = at < m_listed.size();
        switch (event.type) {
        case bench::lmb::Event::Arrived:
            if (listed)
                m_listed[at] = event.info;
            else
                m_listed.append(event.info);
            break;
        case bench::lmb::Event::Left:
            if (listed)
                m_listed.removeAt(at);
            break;
        case bench::lmb::Event::Status:
            if (!event.connected)
                closeDevice(event.info.id, true);
            break;
        }
    }
    const QList<bench::lmb::DeviceInfo> found = m_listed;
    QStringList ids;
    for (const auto& info : found) {
        ids.append(info.id);
        m_known.insert(info.id, info);
    }

    // Open devices that vanished (the library says so, until hot-plug exists).
    QStringList openIds;
    {
        std::lock_guard lock(m_mutex);
        openIds = m_devices.keys();
    }
    for (const QString& id : std::as_const(openIds)) {
        if (!ids.contains(id) || !isConnected(id))
            closeDevice(id, true);
    }

    // Arrivals and departures, announced once the first scan has set the baseline.
    const QStringList before = m_present;
    m_present = ids;
    if (m_scanned) {
        for (const QString& id : ids) {
            if (before.contains(id))
                continue;
            const QString name = m_known.value(id).name;
            EventLog::log(EventLog::Info, u"libmybench"_s, tr("%1 connected").arg(name));
            const bool wasBound = id == m_currentId || m_wanted.values().contains(id);
            if (wasBound) {
                Notifications::instance()->show(Notifications::Success, tr("%1 reconnected").arg(name), {}, {}, {},
                                                u"device:"_s + id);
            }
            emit deviceArrived(id, name);
        }
        for (const QString& id : before) {
            if (ids.contains(id))
                continue;
            const QString name = m_known.value(id).name;
            const bool wasBound = id == m_currentId || m_wanted.values().contains(id);
            if (wasBound) {
                Notifications::instance()->show(Notifications::Error, tr("%1 disconnected").arg(name), {}, {}, {},
                                                u"device:"_s + id);
            }
        }
    }
    m_scanned = true;

    QList<LmbDeviceListModel::Entry> entries;
    bool selectionListed = false;
    for (const auto& info : found) {
        entries.append({info, true});
        selectionListed = selectionListed || info.id == m_currentId;
    }
    // Keep the selection and the bound devices visible while they are unplugged.
    QStringList keep = m_wanted.values();
    if (!m_currentId.isEmpty())
        keep.prepend(m_currentId);
    for (const QString& id : std::as_const(keep)) {
        const bool listed = std::any_of(entries.begin(), entries.end(), [&](const auto& e) { return e.info.id == id; });
        if (!listed) {
            entries.append({m_known.contains(id) ? m_known.value(id) : bench::lmb::DeviceInfo{id, {}, id, {}, {}, 0, false},
                            false});
        }
    }
    // Nothing chosen yet: take the first device that streams current (hardware before the simulator).
    if (m_currentId.isEmpty() && m_autoSelect) {
        const bench::lmb::DeviceInfo* pick = nullptr;
        for (const auto& info : found) {
            if (info.has(bench::lmb::Facet::CurrentStream) && (!pick || (pick->simulated && !info.simulated)))
                pick = &info;
        }
        if (pick) {
            m_model->setEntries(entries);   // setCurrent() looks the info up here
            setCurrent(pick->id, false);
            selectionListed = true;
        }
    }
    if (m_model->setEntries(entries))
        emit devicesChanged();

    // Open what is wanted (the selection and the bound devices), close what is not.
    QStringList wanted = m_wanted.values();
    if (!m_currentId.isEmpty())
        wanted.append(m_currentId);
    for (const QString& id : std::as_const(wanted)) {
        if (ids.contains(id) && !device(id))
            openDevice(id);
    }
    {
        std::lock_guard lock(m_mutex);
        openIds = m_devices.keys();
    }
    for (const QString& id : std::as_const(openIds)) {
        if (!wanted.contains(id))
            closeDevice(id, false);
    }
    Q_UNUSED(selectionListed)
#endif
}

void LmbHub::select(const QString& deviceId)
{
    m_autoSelect = false;
    if (deviceId == m_currentId && (device() || deviceId.isEmpty()))
        return;
    const QString previous = m_currentId;
    setCurrent(deviceId, true);
    rescan();   // closes the previous selection unless an instrument is bound to it
    if (!previous.isEmpty() && previous != deviceId)
        emit connectionChanged();
}

void LmbHub::setCurrent(const QString& deviceId, bool persist)
{
    if (deviceId == m_currentId && !deviceId.isEmpty() && m_currentInfo.id == deviceId)
        return;
    m_currentId = deviceId;
    m_currentInfo = {};
    for (const auto& entry : m_model->entries()) {
        if (entry.info.id == deviceId)
            m_currentInfo = entry.info;
    }
    if (persist)
        QSettings().setValue(kCurrentKey, deviceId);
    setLastError({});
    emit currentChanged();
}

bool LmbHub::openDevice(const QString& deviceId)
{
#ifdef MYBENCH_HAVE_LMB
    if (deviceId.isEmpty() || !m_context)
        return false;
    try {
        bench::lmb::DevicePtr dev = m_context->open(deviceId);
        {
            std::lock_guard lock(m_mutex);
            m_devices.insert(deviceId, dev);
        }
        m_known.insert(deviceId, dev->info());
        if (deviceId == m_currentId) {
            m_currentInfo = dev->info();
            setLastError({});
            emit currentChanged();
        }
        emit connectionChanged();
        return true;
    } catch (const mydaq::DeviceError& error) {
        // Kept as the reason shown next to the device; retried at the next poll only when it changes.
        if (deviceId == m_currentId && m_lastError != error.message()) {
            EventLog::log(EventLog::Warning, u"libmybench"_s, error.message());
            setLastError(error.message());
        }
    }
#else
    Q_UNUSED(deviceId)
#endif
    return false;
}

void LmbHub::closeDevice(const QString& deviceId, bool lost)
{
    bench::lmb::DevicePtr dev;
    {
        std::lock_guard lock(m_mutex);
        dev = m_devices.take(deviceId);
    }
    if (!dev)
        return;
    const QString name = dev->info().name;
    dev.reset();   // closes unless a worker still holds it (it stops on deviceLost / connectionChanged)
    if (lost) {
        EventLog::log(EventLog::Warning, u"libmybench"_s, tr("%1 was disconnected").arg(name));
        emit deviceLost(deviceId, name);   // first: the bindings still point at the lost id
    }
    emit connectionChanged();
}

}  // namespace mybench
