// PowerController: the Power Profiler (docs/help/power.md).
//
// Runs on a libmybench device with the CurrentStream facet (the PPK2 or its simulator), chosen in
// the Device menu (LmbHub), not on the myDAQ. The supply controls (source or ammeter mode, voltage,
// DUT power) use the PowerSupply facet when the device has it; the eight logic lines come from the
// LogicInput facet.
//
// The worker pulls the current stream (50 ms reads), writes it uncooked into a TraceBuffer
// (amperes, x = timeline index / rate: the buffer decimates to min/max per pixel itself), writes
// the logic lines into a LogicBuffer, and keeps the statistics of the whole run. Samples lost on
// the wire are written as NaN (a gap in the plot) and counted, never interpolated. The statistics
// of a window of the record are computed on the UI thread from the buffer.
#pragma once

#include <QUrl>

#include "powermath.h"

#include <mybench/instrumentcontroller.h>
#include <mybench/instrumentregistry.h>
#include <mybench/plot/logicbuffer.h>
#include <mybench/plot/tracebuffer.h>

#include <QTimer>
#include <QtQml/qqmlregistration.h>

namespace mybench::instruments {

class PowerController : public InstrumentController
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by the InstrumentRegistry")

    // --- Settings ------------------------------------------------------------------------------
    // Ammeter: the DUT has its own supply, the profiler only measures. Source: the profiler
    // supplies `voltage` to the DUT.
    Q_PROPERTY(SupplyMode supplyMode READ supplyMode WRITE setSupplyMode NOTIFY supplyModeChanged)
    // V. Source mode: what the DUT is supplied with. Ammeter mode: the DUT's voltage, which the
    // current formula and the energy use. Limited to the device's range.
    Q_PROPERTY(double voltage READ voltage WRITE setVoltage NOTIFY voltageChanged)
    Q_PROPERTY(bool logScale READ logScale WRITE setLogScale NOTIFY logScaleChanged)
    // Time window of the plot: 0 = 1 s, 1 = 10 s, 2 = 60 s, 3 = everything recorded.
    Q_PROPERTY(int timeWindow READ timeWindow WRITE setTimeWindow NOTIFY timeWindowChanged)
    Q_PROPERTY(bool showLogic READ showLogic WRITE setShowLogic NOTIFY showLogicChanged)

    // --- Transient controls (never restored: a session must not switch a DUT on) -----------------
    Q_PROPERTY(bool dutPower READ dutPower WRITE setDutPower NOTIFY dutPowerChanged STORED false)
    // Statistics basis: 0 = the whole run, 1 = the selected window.
    Q_PROPERTY(int statsBasis READ statsBasis WRITE setStatsBasis NOTIFY statsBasisChanged STORED false)
    Q_PROPERTY(double selectionFrom READ selectionFrom NOTIFY selectionChanged)   // s
    Q_PROPERTY(double selectionTo READ selectionTo NOTIFY selectionChanged)

    // --- The device -------------------------------------------------------------------------------
    Q_PROPERTY(bool deviceReady READ deviceReady NOTIFY deviceChanged)
    Q_PROPERTY(QString deviceName READ deviceName NOTIFY deviceChanged)
    Q_PROPERTY(bool hasSupply READ hasSupply NOTIFY deviceChanged)
    Q_PROPERTY(bool hasSource READ hasSource NOTIFY deviceChanged)     // the device can supply the DUT
    Q_PROPERTY(bool hasLogic READ hasLogic NOTIFY deviceChanged)
    Q_PROPERTY(double voltageMinimum READ voltageMinimum NOTIFY deviceChanged)
    Q_PROPERTY(double voltageMaximum READ voltageMaximum NOTIFY deviceChanged)
    Q_PROPERTY(double voltageStep READ voltageStep NOTIFY deviceChanged)

    // --- Results ------------------------------------------------------------------------------------
    Q_PROPERTY(mybench::plot::TraceBuffer* current READ current CONSTANT)   // A, x in s
    Q_PROPERTY(mybench::plot::LogicBuffer* logic READ logic CONSTANT)       // D0..D7, x in s
    // Readouts of the chosen basis (run or window); NaN when there is nothing.
    Q_PROPERTY(double meanCurrent READ meanCurrent NOTIFY statsChanged)     // A
    Q_PROPERTY(double minCurrent READ minCurrent NOTIFY statsChanged)
    Q_PROPERTY(double maxCurrent READ maxCurrent NOTIFY statsChanged)
    Q_PROPERTY(double charge READ charge NOTIFY statsChanged)               // C
    Q_PROPERTY(double energy READ energy NOTIFY statsChanged)               // J, charge x voltage
    Q_PROPERTY(double duration READ duration NOTIFY statsChanged)           // s, lost samples included
    Q_PROPERTY(QString chargeText READ chargeText NOTIFY statsChanged)      // "12.3 mC" or "1.2 mAh"
    Q_PROPERTY(QString energyText READ energyText NOTIFY statsChanged)
    Q_PROPERTY(qulonglong lostSamples READ lostSamples NOTIFY statsChanged)
    Q_PROPERTY(int gapCount READ gapCount NOTIFY statsChanged)
    Q_PROPERTY(double latestCurrent READ latestCurrent NOTIFY statsChanged) // mean of the last block, A
    // Decade bounds of the run's currents (A), for a log axis: the lowest positive value down to its
    // decade, the maximum up to its decade; 1 uA .. 1 mA before there is data.
    Q_PROPERTY(double logRangeMin READ logRangeMin NOTIFY statsChanged)
    Q_PROPERTY(double logRangeMax READ logRangeMax NOTIFY statsChanged)

public:
    enum SupplyMode { Ammeter, Source };
    Q_ENUM(SupplyMode)

    PowerController();
    ~PowerController() override { shutdown(); }

    SupplyMode supplyMode() const { return m_supplyMode; }
    void setSupplyMode(SupplyMode mode);
    double voltage() const { return m_voltage; }
    void setVoltage(double volts);
    bool logScale() const { return m_logScale; }
    void setLogScale(bool log);
    int timeWindow() const { return m_timeWindow; }
    void setTimeWindow(int index);
    bool showLogic() const { return m_showLogic; }
    void setShowLogic(bool show);
    bool dutPower() const { return m_dutPower; }
    void setDutPower(bool on);
    int statsBasis() const { return m_statsBasis; }
    void setStatsBasis(int basis);
    double selectionFrom() const { return m_selFrom; }
    double selectionTo() const { return m_selTo; }
    // The window of the record the statistics use (statsBasis 1). Clamped to the record.
    Q_INVOKABLE void setSelection(double from, double to);
    // Selects the last `seconds` of the record (all of it when shorter).
    Q_INVOKABLE void selectLatest(double seconds);
    Q_INVOKABLE void clearRecord();
    // The record as a PowerProfiler capture (.ppk2, through libmybench's file writer) and back. Opening
    // replaces the record (offline: nothing to run); both return false and set lastFileError().
    // The one-time "this powers the connected circuit" confirmation (remembered in the settings).
    Q_PROPERTY(bool dutPowerConfirmed READ dutPowerConfirmed NOTIFY dutPowerConfirmedChanged)
    Q_INVOKABLE void confirmDutPower();
    bool dutPowerConfirmed() const;
    Q_INVOKABLE bool saveCapture(const QUrl& file);
    Q_INVOKABLE bool openCapture(const QUrl& file);
    Q_INVOKABLE QString lastFileError() const { return m_fileError; }

    bool deviceReady() const { return m_deviceReady; }
    QString deviceName() const { return m_deviceName; }
    bool hasSupply() const { return m_hasSupply; }
    bool hasSource() const { return m_hasSource; }
    bool hasLogic() const { return m_hasLogic; }
    double voltageMinimum() const { return m_voltageMin; }
    double voltageMaximum() const { return m_voltageMax; }
    double voltageStep() const { return m_voltageStep; }

    plot::TraceBuffer* current() { return &m_current; }
    plot::LogicBuffer* logic() { return &m_logic; }
    double meanCurrent() const { return m_shown.mean(); }
    double minCurrent() const { return m_shown.minimum; }
    double maxCurrent() const { return m_shown.maximum; }
    double charge() const { return m_shown.hasData() ? m_shown.charge() : qQNaN(); }
    double energy() const { return m_shown.hasData() ? m_shown.energy(m_voltage) : qQNaN(); }
    double duration() const { return m_shown.duration(); }
    QString chargeText() const { return formatCharge(charge()); }
    QString energyText() const { return formatEnergy(energy()); }
    qulonglong lostSamples() const { return m_shown.lostSamples; }
    int gapCount() const { return int(m_shown.gapCount); }
    double latestCurrent() const { return m_latest; }
    double logRangeMin() const;
    double logRangeMax() const;
    // Statistics of the whole run so far (the worker's, as last published).
    const CurrentStats& runStats() const { return m_run; }

protected:
    WorkerFunction createWorker() override;
    void onRestart() override;
    void onStarted() override;
    void onFinished() override;
    void applySafeState() override;
    mybench::DataTable exportTable() const override;

signals:
    void dutPowerConfirmedChanged();
    void supplyModeChanged();
    void voltageChanged();
    void logScaleChanged();
    void timeWindowChanged();
    void showLogicChanged();
    void dutPowerChanged();
    void statsBasisChanged();
    void selectionChanged();
    void deviceChanged();
    void statsChanged();

private:
    QString m_fileError;
    void refreshDevice();
    void updateShown();
    void applyLive();
    void adoptRunStats(const CurrentStats& stats, double latest);

    SupplyMode m_supplyMode = Ammeter;
    double m_voltage = 3.3;
    bool m_logScale = false;
    int m_timeWindow = 1;
    bool m_showLogic = true;
    bool m_dutPower = false;
    int m_statsBasis = 0;
    double m_selFrom = 0;
    double m_selTo = 0;

    bool m_deviceReady = false;
    QString m_deviceName;
    bool m_hasSupply = false;
    bool m_hasSource = false;
    bool m_hasLogic = false;
    double m_voltageMin = 0.8;
    double m_voltageMax = 5.0;
    double m_voltageStep = 0;

    plot::TraceBuffer m_current;
    plot::LogicBuffer m_logic;
    CurrentStats m_run;
    CurrentStats m_shown;
    double m_latest = qQNaN();
    double m_dt = 1e-5;
    QTimer m_selectionTimer;
};

void registerPower(InstrumentRegistry& registry);

}  // namespace mybench::instruments
