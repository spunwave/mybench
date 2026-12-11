# Power Profiler

Current of a device under test (DUT) over time, with charge and energy. Works with a PPK2 or the
simulated one (`Simulated` power profiler in the Device menu); needs no myDAQ.

## Device

Pick the profiler in the **Device** menu: the entries below the myDAQ belong to libmybench
devices. The simulator is always listed. The profiler stays open while it is selected, and a DUT
it powers is switched off when mybench closes.

## Supply

| Control | Effect |
|---|---|
| **Ammeter** | The DUT has its own supply; the profiler only measures its current |
| **Source** | The profiler supplies the DUT with the set voltage |
| **Voltage** | Limited to the device's range (PPK2: 0.8 to 5 V). In ammeter mode it is the DUT's voltage: the current formula and the energy use it |
| **DUT power** | Connects the DUT; no current flows (the trace stays at zero) while it is off. The first time, mybench asks to confirm ("This powers the connected circuit from the PPK2 at X V"); the answer is remembered. Connects the DUT. Changing the mode first disconnects it. **Stop** of an idle instrument, or closing the panel, disconnects it |

The mode and the voltage cannot change while a run is going: changing them then restarts the run.

## Display

- The plot keeps the min and max of every pixel column, so a short spike stays visible at any zoom.
  **Scale** switches between linear and logarithmic; the time window (1 s, 10 s, 1 min, all) is in
  the plot toolbar. The record keeps the last 60 s.
- The logic lines D0 to D7 are drawn under the current on the same time axis.
- **Samples lost** on the way from the device are shown as a gap in the trace and counted under
  **Lost**. They are never interpolated: they count as time, not as charge.

## Readouts

**Mean, Min, Max, Charge, Energy** and **Lost** of the whole run (**Run**) or of a window of the
record (**Window**: drag the highlighted span, or its edges, in the plot). Charge is in coulombs, or in
Ah from 1 mAh up; energy is the charge times the set voltage.

## Several devices

With two profilers connected, a picker in the pane header chooses which one the Power Profiler
uses; a session remembers the choice. Each profiler can only be used by one run at a time.

## Save and open

**Save…** writes the record as a PowerProfiler capture (`.ppk2`: current and logic lines), **Open…**
shows one offline (the record on screen is replaced). Lost samples are saved as gaps.

## Export

**Export data** writes the record as time and current, the mean of every 100 samples.
