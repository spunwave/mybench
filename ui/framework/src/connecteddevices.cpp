#include "mybench/connecteddevices.h"

#include "mybench/devicehub.h"
#include "mybench/instrumentcontroller.h"
#include "mybench/instrumentregistry.h"
#include "mybench/lmbhub.h"
#include "mybench/units.h"

#include <QJSEngine>

using namespace Qt::StringLiterals;

namespace mybench {

namespace {

const QStringList kMydaqFacets = {u"analog-input"_s, u"analog-output"_s, u"digital-io"_s,
                                  u"dmm"_s, u"counter"_s, u"frequency-output"_s};

// What a facet list means to a person ("a current stream").
QString facetWord(const QString& facet)
{
    if (facet == u"current-stream"_s)
        return QObject::tr("current measurement");
    if (facet == u"power-supply"_s)
        return QObject::tr("a power supply");
    if (facet == u"logic-input"_s)
        return QObject::tr("logic inputs");
    return facet;
}

}  // namespace

ConnectedDevices::ConnectedDevices(QObject* parent) : QAbstractListModel(parent)
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(0);
    connect(&m_timer, &QTimer::timeout, this, &ConnectedDevices::refresh);

    DeviceHub* mydaq = DeviceHub::instance();
    for (auto signal : {&DeviceHub::currentChanged, &DeviceHub::connectionChanged, &DeviceHub::simulatorChanged,
                        &DeviceHub::unavailableChanged})
        connect(mydaq, signal, this, &ConnectedDevices::invalidate);
    LmbHub* lmb = LmbHub::instance();
    for (auto signal : {&LmbHub::devicesChanged, &LmbHub::currentChanged, &LmbHub::connectionChanged})
        connect(lmb, signal, this, &ConnectedDevices::invalidate);

    // The registry creates its own singleton from here: attach once the event loop runs.
    QTimer::singleShot(0, this, [this] {
        InstrumentRegistry* registry = InstrumentRegistry::instance();
        auto watch = [this](InstrumentController* c) {
            connect(c, &InstrumentController::deviceBindingChanged, this, &ConnectedDevices::invalidate);
            connect(c, &InstrumentController::deviceStatusChanged, this, &ConnectedDevices::invalidate);
            connect(c, &InstrumentController::deviceSummaryChanged, this, &ConnectedDevices::invalidate);
        };
        for (InstrumentController* c : registry->controllers())
            watch(c);
        connect(registry, &InstrumentRegistry::controllerCreated, this, [this, watch](InstrumentController* c) {
            watch(c);
            invalidate();
        });
        invalidate();
    });
}

ConnectedDevices* ConnectedDevices::instance()
{
    static ConnectedDevices* const devices = new ConnectedDevices;
    return devices;
}

ConnectedDevices* ConnectedDevices::create(QQmlEngine*, QJSEngine*)
{
    ConnectedDevices* devices = instance();
    QJSEngine::setObjectOwnership(devices, QJSEngine::CppOwnership);
    return devices;
}

void ConnectedDevices::invalidate()
{
    m_dirty = true;
    if (!m_rebuilding && !m_timer.isActive())
        m_timer.start();
}

// A getter brings stale entries up to date, but announces it only once the caller is done: a
// changed() emitted while a QML binding is still evaluating (DeviceButton.focused) is a binding loop.
void ConnectedDevices::flush() const
{
    if (!m_dirty)
        return;
    auto* self = const_cast<ConnectedDevices*>(this);
    if (self->rebuildNow(false))
        QMetaObject::invokeMethod(self, &ConnectedDevices::changed, Qt::QueuedConnection);
}

void ConnectedDevices::refresh()
{
    rebuildNow(true);
}

bool ConnectedDevices::rebuildNow(bool announce)
{
    if (m_rebuilding)
        return false;
    m_timer.stop();
    m_rebuilding = true;
    rebuild(announce);
    m_rebuilding = false;
    return true;
}

void ConnectedDevices::rebuild(bool announce)
{
    QList<Entry> entries;

    // The myDAQ: the selected unit (real or simulated).
    DeviceHub* mydaq = DeviceHub::instance();
    if (!mydaq->currentId().isEmpty()) {
        Entry e;
        e.id = mydaq->currentId();
        e.kind = u"mydaq"_s;
        e.family = u"mydaq"_s;
        e.name = mydaq->name().isEmpty() ? tr("myDAQ") : mydaq->name();
        e.serial = mydaq->serialNumber();
        e.simulated = mydaq->isSimulated();
        e.selected = true;
        e.facets = kMydaqFacets;
        switch (mydaq->connectionState()) {
        case DeviceHub::Connected:
            e.state = u"connected"_s;
            e.stateText = tr("Connected");
            break;
        case DeviceHub::Resetting:
            e.state = u"resetting"_s;
            e.stateText = tr("Resetting");
            break;
        default:
            e.state = u"disconnected"_s;
            e.stateText = tr("Disconnected");
            break;
        }
        entries.append(e);
    }

    // The libmybench devices, with what the instruments bound to them do.
    LmbHub* lmb = LmbHub::instance();
    const QList<InstrumentController*> controllers = InstrumentRegistry::instance()->controllers();
    for (const auto& item : lmb->devices()->entries()) {
        Entry e;
        e.id = item.info.id;
        e.kind = u"lmb"_s;
        e.family = item.info.family;
        e.name = item.info.name;
        e.serial = item.info.serial;
        e.simulated = item.info.simulated;
        e.selected = e.id == lmb->currentId();
        e.facets = item.info.facetNames();
        for (InstrumentController* c : controllers) {
            if (!c->usesLmbDevice() || c->deviceId() != e.id)
                continue;
            e.instruments.append(c->title());
            if (c->isRunning() && !c->deviceStatus().isEmpty())
                e.activity = c->deviceStatus();
            if (e.summary.isEmpty())
                e.summary = c->deviceSummary();
        }
        e.state = item.connected ? u"connected"_s : u"disconnected"_s;
        e.stateText = !item.connected ? tr("Disconnected")
                      : e.activity.isEmpty() ? tr("Connected")
                                             : e.activity.left(1).toUpper() + e.activity.mid(1);
        entries.append(e);
    }

    beginResetModel();
    m_entries = entries;
    endResetModel();
    m_dirty = false;
    ++m_revision;
    if (announce)
        emit changed();
}

int ConnectedDevices::count() const
{
    flush();
    return int(m_entries.size());
}

bool ConnectedDevices::hasMydaq() const
{
    flush();
    return !m_entries.isEmpty() && m_entries.first().kind == u"mydaq"_s;
}

bool ConnectedDevices::mydaqConnected() const
{
    flush();
    return hasMydaq() && m_entries.first().state != u"disconnected"_s;
}

void ConnectedDevices::setFocusedInstrument(const QString& instrumentId)
{
    // A secondary view ("gen/editor") belongs to its instrument.
    const QString id = instrumentId.section(u'/', 0, 0);
    if (m_focused == id)
        return;
    m_focused = id;
    invalidate();
}

QVariantMap ConnectedDevices::toMap(const Entry& e) const
{
    return {{u"deviceId"_s, e.id},       {u"kind"_s, e.kind},           {u"name"_s, e.name},
            {u"family"_s, e.family},     {u"serialNumber"_s, e.serial}, {u"simulated"_s, e.simulated},
            {u"state"_s, e.state},       {u"stateText"_s, e.stateText}, {u"activity"_s, e.activity},
            {u"facets"_s, e.facets},     {u"selected"_s, e.selected},   {u"summary"_s, e.summary},
            {u"instruments"_s, e.instruments}};
}

QVariantMap ConnectedDevices::device(const QString& deviceId) const
{
    flush();
    for (const Entry& e : m_entries) {
        if (e.id == deviceId)
            return toMap(e);
    }
    return {};
}

QString ConnectedDevices::activity(const QString& deviceId) const
{
    flush();
    for (const Entry& e : m_entries) {
        if (e.id == deviceId)
            return e.activity;
    }
    return {};
}

QVariantMap ConnectedDevices::focusedDevice() const
{
    flush();
    InstrumentController* c = m_focused.isEmpty() ? nullptr : InstrumentRegistry::instance()->controller(m_focused);
    if (c && c->usesLmbDevice()) {
        const QVariantMap map = device(c->deviceId());
        if (!map.isEmpty())
            return map;
        // Nothing bound yet (no device with the facets): the instrument's own words.
        return {{u"deviceId"_s, QString()}, {u"kind"_s, u"lmb"_s}, {u"name"_s, QString()},
                {u"state"_s, u"none"_s}, {u"stateText"_s, tr("No device")}, {u"activity"_s, QString()}};
    }
    if (!m_entries.isEmpty() && m_entries.first().kind == u"mydaq"_s)
        return toMap(m_entries.first());
    return {};
}

QString ConnectedDevices::statusLine() const
{
    flush();
    InstrumentController* c = m_focused.isEmpty() ? nullptr : InstrumentRegistry::instance()->controller(m_focused);
    if (!c && m_focused.isEmpty()) {
        // No instrument in the focused pane (the Overview): what the running devices do.
        QStringList busy;
        QString only;
        for (const Entry& e : std::as_const(m_entries)) {
            if (e.kind == u"lmb"_s && !e.activity.isEmpty()) {
                busy << e.name;
                only = tr("%1 · %2").arg(e.name, e.activity);
            }
        }
        if (busy.size() == 1)
            return only;
        if (busy.size() > 1)
            return tr("%1 devices busy").arg(busy.size());
        return {};
    }
    if (!c || !c->usesLmbDevice())
        return {};
    const QString name = c->deviceName();
    if (name.isEmpty())
        return tr("No device for %1").arg(c->shortTitle());
    if (!LmbHub::instance()->isPresent(c->deviceId()))
        return tr("%1 · disconnected").arg(name);
    if (c->isRunning() && !c->deviceStatus().isEmpty())
        return tr("%1 · %2").arg(name, c->deviceStatus());
    return tr("%1 · idle").arg(name);
}

QString ConnectedDevices::overviewText() const
{
    flush();
    QStringList lines;
    for (const Entry& e : m_entries)
        lines << tr("%1: %2").arg(e.name, e.stateText.toLower());
    return lines.join(u'\n');
}

QString ConnectedDevices::facetPhrase(const QStringList& facets)
{
    QStringList words;
    for (const QString& f : facets)
        words << facetWord(f);
    return words.join(tr(" and "));
}

bool ConnectedDevices::available(const InstrumentDescriptor& d) const
{
    flush();
    if (d.requiredFacets.isEmpty())
        return mydaqConnected();
    return LmbHub::instance()->anyProvides(d.requiredFacets);
}

QString ConnectedDevices::reason(const InstrumentDescriptor& d) const
{
    if (available(d))
        return {};
    if (d.requiredFacets.isEmpty())
        return tr("Needs a myDAQ. Plug one in, or choose Simulated Device in the Device menu.");
    return tr("Needs a device with %1, such as a Power Profiler PPK2. Connect one, or choose the simulated one in the Device menu.")
        .arg(facetPhrase(d.requiredFacets));
}

bool ConnectedDevices::instrumentAvailable(const QString& instrumentId) const
{
    const InstrumentDescriptor* d = InstrumentRegistry::instance()->descriptor(instrumentId);
    return d ? available(*d) : false;
}

QString ConnectedDevices::unavailableReason(const QString& instrumentId) const
{
    const InstrumentDescriptor* d = InstrumentRegistry::instance()->descriptor(instrumentId);
    return d ? reason(*d) : QString();
}

int ConnectedDevices::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid())
        return 0;
    flush();
    return int(m_entries.size());
}

QVariant ConnectedDevices::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    const Entry& e = m_entries.at(index.row());
    switch (role) {
    case DeviceIdRole: return e.id;
    case KindRole: return e.kind;
    case NameRole: return e.name;
    case FamilyRole: return e.family;
    case SerialNumberRole: return e.serial;
    case SimulatedRole: return e.simulated;
    case StateRole: return e.state;
    case StateTextRole: return e.stateText;
    case ActivityRole: return e.activity;
    case FacetsRole: return e.facets;
    case SelectedRole: return e.selected;
    case SummaryRole: return e.summary;
    case InstrumentsRole: return e.instruments;
    default: return {};
    }
}

QHash<int, QByteArray> ConnectedDevices::roleNames() const
{
    return {
        {DeviceIdRole, "deviceId"}, {KindRole, "kind"}, {NameRole, "name"}, {FamilyRole, "family"},
        {SerialNumberRole, "serialNumber"}, {SimulatedRole, "simulated"}, {StateRole, "state"},
        {StateTextRole, "stateText"}, {ActivityRole, "activity"}, {FacetsRole, "facets"},
        {SelectedRole, "selected"}, {SummaryRole, "summary"}, {InstrumentsRole, "instruments"},
    };
}

}  // namespace mybench
