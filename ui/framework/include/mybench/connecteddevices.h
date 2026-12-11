// ConnectedDevices: every device of the bench in one list.
//
// The myDAQ (DeviceHub, one selected unit) and the devices of libmybench (LmbHub: PPK2 and its
// simulator, later more) stay separate providers; this singleton merges what the shell shows about
// them: the device chip, the Device menu, the status bar, the Overview cards, and which instruments
// can run (a myDAQ instrument needs the myDAQ, one with requiredFacets needs a device with them).
// It owns nothing: it is rebuilt from the hubs and the controllers.
//
// Instrument availability (documented in docs/UI.md): an instrument whose device is missing is
// shown greyed out, with a tooltip saying what it needs, and stays clickable (its panel explains).
// It is never hidden.
//
// QML: the `ConnectedDevices` singleton (a list model). UI thread only.
#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

QT_BEGIN_NAMESPACE
class QQmlEngine;
class QJSEngine;
QT_END_NAMESPACE

namespace mybench {

struct InstrumentDescriptor;

class ConnectedDevices : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(int count READ count NOTIFY changed)
    Q_PROPERTY(bool hasMydaq READ hasMydaq NOTIFY changed)           // a myDAQ (real or simulated) is selected
    Q_PROPERTY(bool mydaqConnected READ mydaqConnected NOTIFY changed)
    // The instrument whose device the chip and the status bar show ("" = the Overview / none). Set by the shell.
    Q_PROPERTY(QString focusedInstrument READ focusedInstrument WRITE setFocusedInstrument NOTIFY changed)
    // Device of the focused instrument: { deviceId, kind, name, state, stateText, activity } ({} when none).
    Q_PROPERTY(QVariantMap focusedDevice READ focusedDevice NOTIFY changed)
    // "Simulated PPK2 · streaming 100 kS/s" for the focused instrument when it runs on a libmybench
    // device ("" for the myDAQ instruments, whose status bar keeps the resource summary).
    Q_PROPERTY(QString statusLine READ statusLine NOTIFY changed)
    // One line per device, for tooltips: "Simulated myDAQ: connected\nSimulated PPK2: streaming 100 kS/s".
    Q_PROPERTY(QString overviewText READ overviewText NOTIFY changed)
    Q_PROPERTY(int revision READ revision NOTIFY changed)

public:
    enum Role {
        DeviceIdRole = Qt::UserRole + 1,
        KindRole,        // "mydaq" | "lmb"
        NameRole,
        FamilyRole,      // "mydaq", "ppk2"
        SerialNumberRole,
        SimulatedRole,
        StateRole,       // "connected" | "disconnected" | "resetting"
        StateTextRole,   // "Connected", "Streaming 100 kS/s", "Disconnected"
        ActivityRole,    // what instruments do with it now ("streaming 100 kS/s"), "" idle
        FacetsRole,
        SelectedRole,    // the device of its hub's selection (Device menu check mark)
        SummaryRole,     // [{ label, value }] readouts of the instrument bound to it (supply mode, voltage...)
        InstrumentsRole, // titles of the instruments bound to it
    };
    Q_ENUM(Role)

    static ConnectedDevices* instance();
    static ConnectedDevices* create(QQmlEngine*, QJSEngine*);

    int count() const;
    bool hasMydaq() const;
    bool mydaqConnected() const;
    QString focusedInstrument() const { return m_focused; }
    void setFocusedInstrument(const QString& instrumentId);
    QVariantMap focusedDevice() const;
    QString statusLine() const;
    QString overviewText() const;
    int revision() const { return m_revision; }

    // Row of a device id as a map (the roles), {} when unknown.
    Q_INVOKABLE QVariantMap device(const QString& deviceId) const;
    // Text for a Device menu entry of a libmybench device: its activity ("streaming 100 kS/s"), or "".
    Q_INVOKABLE QString activity(const QString& deviceId) const;
    // Whether the instrument can run: the myDAQ instruments need the myDAQ, the others a connected
    // device with their facets. And what to tell the user when not.
    Q_INVOKABLE bool instrumentAvailable(const QString& instrumentId) const;
    Q_INVOKABLE QString unavailableReason(const QString& instrumentId) const;
    bool available(const InstrumentDescriptor& descriptor) const;
    QString reason(const InstrumentDescriptor& descriptor) const;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

public slots:
    // Rebuilds now (otherwise: once per event-loop turn after a change).
    void refresh();

signals:
    void changed();

private:
    struct Entry {
        QString id, kind, name, family, serial, state, stateText, activity;
        bool simulated = false;
        bool selected = false;
        QStringList facets;
        QVariantList summary;
        QStringList instruments;
    };

    explicit ConnectedDevices(QObject* parent = nullptr);
    void invalidate();
    void flush() const;
    bool rebuildNow(bool announce);   // false while a rebuild runs
    void rebuild(bool announce);
    static QString facetPhrase(const QStringList& facets);
    QVariantMap toMap(const Entry& entry) const;

    QList<Entry> m_entries;
    QString m_focused;
    QTimer m_timer;
    int m_revision = 0;
    bool m_dirty = true;
    bool m_rebuilding = false;
};

}  // namespace mybench
