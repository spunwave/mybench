# Multimeter

Isolated meter for voltage, current, resistance, diode and continuity.

## Wiring

| Function | Red lead | Black lead |
|---|---|---|
| DC V, AC V, **Ω**, **Diode**, **Continuity** | HI (V Ω) | COM |
| DC A, AC A | HI (A), in series | COM |

- Low-voltage circuits only: 60 V DC, 20 V AC RMS. The current input is fused (1 A).
- Resistance, diode, continuity: circuit off. **Wiring** tool shows the jacks to use.
- Independent of AI and AO: runs beside any instrument.

## Header

| Control | Effect |
|---|---|
| **Run** / **Stop** | Measure continuously |
| **Single** | One reading |
| **Hold** | Freeze the readout now, measuring continues |
| **Touch-Hold** | Lock the readout by itself once the reading is stable, with a short beep. See Touch-hold |
| **Relative** | Take the reading on screen as zero and show the difference. See Relative |

## Function

| Button | Ranges |
|---|---|
| **DC V** | 200mV, 2V, 20V, 60V |
| **AC V** | 200mV, 2V, 20V (RMS) |
| **DC A**, **AC A** | 20mA, 200mA, 1A |
| **Ω** | 200Ω to 20MΩ, six decades |
| **Diode** | 2V, drives 1 mA |
| **Continuity** | Auto only; tone below 15 Ω |

**Range**: **Auto** or a fixed range. A real myDAQ pauses about 2.5 s on each range change.

## Readout

| Item | Meaning |
|---|---|
| Value | 3½ digits |
| `+Over` | Input beyond the range |
| `OPEN` | Diode open or reversed |
| `HOLD` | The readout is frozen: **Hold**, or **Touch-Hold** has locked |
| Touch-hold ready | **Touch-Hold** is on and waiting for a stable value |
| Open, Conducts | Continuity 15 Ω or more; diode state |
| Range | Range **Auto** picked |
| Δ from | Null value while **Relative** is on (`Δ pending`: no reading to take yet) |
| Min, Max, Mean, σ, Count | Since function change or **Reset Statistics** |

## Touch-hold

Switch **Touch-Hold** on, touch the probes to the circuit, and the readout locks by itself, so both hands stay on the probes. The beep says it locked; the caption shows `HOLD`.

- **Stable** means the last 4 readings, all on the same range, lie within 2 counts of that range (0.1 % of full scale at least). A change of range restarts the count. A real myDAQ gives a reading every 0.5 s, so a lock takes about 2 s.
- **Re-arm**: lift the probes. Two readings in a row that are `+Over` (open circuit) or near zero (under 5 counts) release the lock; the readout is live again and the next stable value locks. Resistance only releases on `+Over`: shorted leads are a real value.
- Continuity has no touch-hold (its tone is the feature). **Touch-Hold** off, or pressing **Hold**, frees the readout. Statistics, trend and log keep running while locked.
- The **Touch-hold beep** option turns the beep off. **Touch-Hold** is saved with the session.

## Relative

**Relative** takes the reading on screen as the offset and shows every later reading minus it (`Δ from` in the caption). With an overload on screen, it waits for the first real reading.

- Use it for test-lead resistance (short the leads, press **Relative**), a voltage offset or a current offset.
- It belongs to one function: changing the function clears it, because the offset has another unit. Changing the range keeps it, also while **Auto** moves between ranges.
- The offset is saved with the session, for the function it was taken on. The log and **Export Data** keep the offset beside the values.
- While **Touch-Hold** has locked a reading, **Relative** takes the locked value.

## Tools

| Tool | Contents |
|---|---|
| **Logging** | **Record**; **Write to file** (tab, or CSV by name); **Save Log…**; **Clear** |
| **Wiring** | Jack diagram for the function |
| **Options** | **Measure when shown**; **Continuity tone**; **Touch-hold beep** |

## Keys

| Key | Effect |
|---|---|
| 1 to 7 | Select function, in order |
| Space | **Run** / **Stop** |
| Shift+Space | **Single** |

## Tips

- **Relative** with shorted leads removes lead resistance.
- Reading a resistor with both hands on the probes: **Touch-Hold**, touch, wait for the beep.
- Small value on a big range: pick a smaller range.
- Overload gives gaps in the trend.
- Current reads 0: red lead in HI (A); check the fuse.

See [Getting started](app.md).
