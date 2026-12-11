# Data Logger

Signals to a live chart and a file: AI 0, AI 1 and the multimeter, from 1 S/s up to the full 200 kS/s (free-flow).

## Wiring

| Channel | myDAQ terminals |
|---|---|
| **AI 0**, **AI 1** | AI x+ / AI x−, differential, same rate |
| **DMM** | Banana jacks as in Multimeter |

- Shares the analog inputs with Scope, Spectrum and Bode.
- The meter delivers 2 readings per second whatever the rate.

## Header

| Control | Effect |
|---|---|
| **Run** / **Stop** | Watch the signals, nothing saved |
| Rate knob | 1 S/s to 200 kS/s per channel; above 1 kS/s it is a [free-flow capture](#free-flow-capture) |
| **Record** / **Stop Rec** | Write the file; also starts an idle logger |

Channels, rate and limits lock while running.

## Channel cards

| Card | Controls |
|---|---|
| **AI 0**, **AI 1** | Switch; range in use shown (±2 V or ±10 V) |
| **DMM** | Switch; function **DC V** **AC V** **DC A** **AC A** **Ohms**; **Range** |
| **Recording** | File name, size, time; **Pause** / **Resume** writing, the chart keeps running |

## Tools

| Tool | Contents |
|---|---|
| **Log File** | **Folder**, **File name**, **Date in file name**, **Format**, **Timestamps**, **Append to file**, **Record on Run**, **Stop after**, **Show Folder** |
| **Limits** | **Minimum input (V)**, **Maximum input (V)**; within ±2 V uses the ±2 V range |
| **Display** | **Follow** the newest data; overview strip |

## Formats

| Format | Layout |
|---|---|
| **Tab** | `.tsv`, `#` header lines, time in seconds |
| **Comma** | `.csv`, same layout |
| **ELVISmx** | `.txt`, AI only, absolute time, exponent notation |
| **Capture** | `.mbcap`, AI only, compact binary: 4 bytes per sample, gaps recorded, for rates above 10 kS/s |

Existing files are never overwritten: `_2`, `_3` are added.

## Free-flow capture

Above 1 kS/s the Logger streams AI 0 and AI 1 without a trigger and without a break, as a logic
analyser would: set the time (**Stop after**, in seconds), press **Run** or **Record**, then scroll and zoom the
whole capture. For example, 10 s of both channels at 200 kS/s is 4 million samples.

| Item | Rule |
|---|---|
| Rate | Up to the myDAQ's 200 kS/s per channel, both channels together (about 800 kB/s over USB) |
| **Free-flow** card | Shows what the channels and rate cost: USB, file size per second, how much the chart keeps, and what is refused |
| Refused | A text file above 10 kS/s per channel (use **Capture**), the DMM above 1 kS/s, less than 200 MB free on the disk |
| Chart | Keeps the newest 20 million samples per channel (100 s at 200 kS/s); older data is only in the file, so memory does not grow |
| Set time | **Stop after** ends the run on the exact sample, with or without a file |
| Time window | 10 ms to 1 h, All; wheel and drag zoom and pan, the strip below shows the whole run |

**Gaps are never hidden.** If the computer does not read fast enough, the device buffer overflows and samples are
lost. The Logger restarts the input, draws a red band where the time is missing (the trace is broken there, not joined),
counts it on the **Free-flow** card (`1 gap, 1.55 s lost`), warns, and writes a gap record in the **Capture** file.
A message appears when the device buffer is half full, before anything is lost.

**Scrolling back.** **Open Capture…** in the Log File tool loads a `.mbcap` file; a file longer than the chart
keeps shows one window, and **From** moves it. **Convert…** writes the whole file (or all of it, memory-free) as
CSV, TSV or 16-bit WAV; gaps are marked in the text and are silence in the WAV.

## Chart

| Action | Effect |
|---|---|
| Toolbar span | 10 ms to 1 h, All |
| Wheel, drag | Zoom, pan; stops **Follow** |
| **Clear** | Chart and statistics, not the file |
| Cards | Latest value, min, max, mean, σ |

## Keys

| Key | Effect |
|---|---|
| Space | **Run** / **Stop** |

## Tips

- Limits narrower than ±2 V give finer resolution.
- The file is flushed continuously: a crash keeps everything.
- Close other programs for long captures at full rate; the **Free-flow** card shows how full the device buffer is.
- Export Data (Ctrl+E) saves what the chart holds.

See [Getting started](app.md).
