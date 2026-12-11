#include "powermath.h"

#include <mybench/units.h>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace mybench::instruments {

void CurrentStats::addValid(double amps)
{
    ++samples;
    sum += amps;
    minimum = std::isnan(minimum) ? amps : std::min(minimum, amps);
    maximum = std::isnan(maximum) ? amps : std::max(maximum, amps);
    if (amps > 0)
        minPositive = std::isnan(minPositive) ? amps : std::min(minPositive, amps);
}

void CurrentStats::addGap(quint64 lost)
{
    if (lost == 0)
        return;
    lostSamples += lost;
    ++gapCount;
}

double CurrentStats::mean() const
{
    return samples > 0 ? sum / double(samples) : std::numeric_limits<double>::quiet_NaN();
}

CurrentStats windowStats(const plot::TraceSnapshot& trace, double from, double to)
{
    CurrentStats stats;
    if (!trace || trace->empty() || !(to > from))
        return stats;
    stats.dt = trace->dx;
    const size_t first = trace->lowerBound(from);
    const size_t last = trace->lowerBound(to);
    bool inGap = false;
    for (size_t i = first; i < last; ++i) {
        const double y = trace->yAt(i);
        if (std::isnan(y)) {
            ++stats.lostSamples;
            if (!inGap)
                ++stats.gapCount;
            inGap = true;
        } else {
            inGap = false;
            stats.addValid(y);
        }
    }
    return stats;
}

QString formatCharge(double coulombs)
{
    if (std::isnan(coulombs))
        return u"—"_s;
    // Ah from 3.6 C up, as battery capacities are quoted; coulombs with a prefix below.
    if (std::abs(coulombs) >= 3.6)
        return Units::format(coulombs / 3600.0, u"Ah"_s, 4);
    return Units::format(coulombs, u"C"_s, 4);
}

QString formatEnergy(double joules)
{
    if (std::isnan(joules))
        return u"—"_s;
    return Units::format(joules, u"J"_s, 4);
}

}  // namespace mybench::instruments
