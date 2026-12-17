<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/logo-app-dark.svg">
    <img src="docs/images/logo-app.svg" alt="mybench" width="360">
  </picture>
</p>

<p align="center">Free bench instruments for the NI myDAQ and the Nordic PPK2.</p>

![mybench with the oscilloscope and the waveform generator](docs/images/screenshot-scope.png)

Download and documentation: **[mybench.spunwave.com](https://mybench.spunwave.com)**

Runs on macOS 14 or later, Windows 10 and 11, and Linux.

## Build from source

Needs CMake, Ninja and Qt 6.9 or later (with Qt Shader Tools).

```sh
git clone --recursive https://github.com/spunwave/mybench.git
cmake -S mybench -B mybench/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build mybench/build
```

Devices come from [libmybench](https://github.com/spunwave/libmybench) plugins loaded at run time. The
PPK2 plugin is open ([mybench-ppk2](https://github.com/spunwave/mybench-ppk2), a submodule here) and
builds here. The myDAQ plugin (mybench-ni, real and simulated myDAQ) is closed
and not part of this repository: without it a build from source has no myDAQ. The packages on the
website include it.

Licensed under GPL-3.0-or-later ([LICENSE](LICENSE)), with a linking exception ([LICENSE-EXCEPTION.md](LICENSE-EXCEPTION.md)).
