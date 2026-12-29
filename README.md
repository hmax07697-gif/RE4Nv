# RE4Nv

Minimal [REFramework](https://github.com/praydog/REFramework) plugin for **Resident Evil 4 (2023)** that replaces FSR 2 with **DLSS**, adds **NVIDIA Reflex**, and lets you change the **internal resolution scale** (including **Native / DLAA**) from REFramework's menu.

Meant for use with **OptiScaler** and latest REFramework nightlies.

## Features

- **DLSS upscaling before the UI** — supports both `csfda0b956` (e.g. [RE4.Sharpness](https://github.com/illusionyy/Windows-Game-Patches)) and `cs226d3330` (default with RCAS)
- **Resolution Scale** — `Game setting`, `Native (DLAA)`, `Quality`, `Balanced`, `Performance`, `Ultra Performance`
- **NVIDIA Reflex** — `Off`, `On`, `On + Boost` (works with DLSS off)
- **REFramework menu** (`RE4Nv` section) with saved settings in `RE4Nv.ini` and `F9` toggle

## Install

1. Put `RE4Nv.dll` in `<RE4>\reframework\plugins\`.
2. Turn **FSR 2** on in the game's graphics settings.
3. In `OptiScaler.ini`, set `OverlayMenu=true` under `[Menu]`.

Settings save to `<RE4>\RE4Nv.ini`; logs go to `<RE4>\RE4Nv.log`.

## Build

Push to GitHub and download the `RE4Nv` artifact from **Actions** (make sure `.github/workflows/build.yml` is included), or build locally with VS 2022+ and CMake 3.24+:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

## Credits & License

MIT — see [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt). Based on [RE4DLSS](https://github.com/GreatDanish1026/RE4DLSS) (MIT).
