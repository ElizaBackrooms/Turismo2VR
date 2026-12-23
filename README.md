# Turismo2VR

A native OpenXR VR port of **Gran Turismo 2** (1999, PlayStation) for Meta Quest 3 — original C++20 code running standalone on the headset, driven by the data on your own disc. The sequel counterpart to [TurismoVR](https://github.com/ElizaBackrooms/TurismoVR), sharing its engine core and extending it for GT2's larger car roster, courses, and data formats.

> **You supply the game.** This repository contains no copyrighted game assets. Turismo2VR reads cars, courses, textures, and music at runtime from a Gran Turismo 2 `.bin` disc image that you provide from a copy you own.

## What it does

- **Native OpenXR stereo rendering** on Quest 3 (also Quest 2 / Pro / 3S), standalone — no PC streaming
- **Disc-data driven**: ISO9660 reader, GTZIP + gzip inflate, TIM texture decoding, car/course loaders for GT2's data layout
- **Reimplemented simulation**: tire/suspension model, engine and drivetrain, course collision, and AI drivers (`core/physics/`)
- **Cockpit garage**: eight modeled cockpits (JDM 90s, Euro GT, Italian mid-engine, muscle classic, rally WRC, race LM, and more), multiple wheels, seats, and shifters, plus tracked-hand gloves — all GLB assets built for this project
- **6DoF virtual wheel** you grab with tracked hands, plus thumbstick steering mode
- **Audio engine** with music streaming from disc data
- ~44,000 lines of C++ across disc, physics, render, VR, and audio layers, with a host-side test suite (`tests/`)

## Architecture

| Layer | Path | Role |
| --- | --- | --- |
| Disc | `core/disc/` | ISO9660, GTZIP/gzip, TIM textures, car/course/system data loaders |
| Physics | `core/physics/` | Tire/suspension, drivetrain, collision, AI drivers |
| Render | `core/render/` | VR renderer, GLB cockpit loader, bitmap-font UI |
| VR | `core/vr/` | OpenXR session, tracked input, Android entry point |
| Audio | `core/audio/` | Engine audio and disc music streaming |
| App | `app/` | Android/Gradle shell (`com.turismo2vr.app`, arm64-v8a, minSdk 32) |

## Build and install

You need Android Studio / SDK 34 + NDK, a Quest in developer mode, and your own Gran Turismo 2 disc image as a raw `.bin` file.

```powershell
.\scripts\install_quest3.ps1 -BuildIfMissing -DiscPath "C:\path\to\Gran Turismo 2 (USA).bin" -Launch
```

Full SideQuest and manual-install steps, plus controls, are in [scripts/SIDEQUEST_GUIDE.md](scripts/SIDEQUEST_GUIDE.md).

Host tests build with CMake from `tests/` and cover physics, disc assets, game session, and cockpit/VR/audio behavior.

## Status

Active development, newer than TurismoVR. Preservation-style port: original code and tooling, your disc, modern standalone VR hardware. Expect rough edges; issues and test reports from real headsets are welcome.

## Related projects

- [TurismoVR](https://github.com/ElizaBackrooms/TurismoVR) — the original Gran Turismo counterpart
- [silent-hill-decomp](https://github.com/ElizaBackrooms/silent-hill-decomp) — matching decompilation work feeding a Quest VR standalone

## Legal

Fan-made preservation project, not affiliated with Polyphony Digital or Sony Interactive Entertainment. Gran Turismo is a trademark of its respective owner. No game assets are distributed here; you must supply data from a copy you legally own.
