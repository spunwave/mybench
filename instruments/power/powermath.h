// Statistics of a current record: mean, min, max, charge and energy, over a whole run (fed sample
// by sample) or over a window of the recorded trace. Samples lost on the wire count as time but
// not as charge: a gap is never interpolated.
#pragma once

#include <mybench/plot/tracebuffer.h>

#include <QString>
#include <QtGlobal>

#include <limits>

namespace mybench::instruments {

struct CurrentStats
{
    double dt = 0;                 // s per sample
    quint64 samples = 0;           // valid samples
    quint64 lostSamples = 0;       // missing from the timeline (gaps)
    quint64 gapCount = 0;          // number of gaps
    quint64 invalidSamples = 0;    // the device flagged them invalid (no value)
    double sum = 0;                // A, over the valid samples
    double minPositive = std::numeric_limits<double>::quiet_NaN();   // smallest value above 0 (log axis)
    double minimum = std::numeric_limits<double>::quiet_NaN();
    double maximum = std::numeric_limits<double>::quiet_NaN();

    void addValid(double amps);
    void addInvalid() { ++invalidSamples; }
    void addGap(quint64 lost);

    bool hasData() const { return samples > 0; }
    double mean() const;                       // NaN without samples
    double charge() const { return sum * dt; }                    // C (valid samples only)
    // Energy at a constant supply voltage: charge x volts (J). The PPK2's source voltage is the
    // set one, also in ammeter mode (that is the voltage of the current formula).
    double energy(double volts) const { return charge() * volts; }
    double duration() const { return double(samples + lostSamples + invalidSamples) * dt; }   // s
};

// The recorded trace between two times (s on the timeline). NaN samples are gaps.
CurrentStats windowStats(const plot::TraceSnapshot& trace, double from, double to);

// Charge in C (or Ah from 3.6 C), energy in J, with SI prefixes.
QString formatCharge(double coulombs);
QString formatEnergy(double joules);

}  // namespace mybench::instruments
