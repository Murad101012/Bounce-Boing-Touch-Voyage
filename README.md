<p align="center">
  <img src="docs/media/logo.png" alt="Bounce Boing Touch Voyage" width="420" />
</p>

<h1 align="center">Bounce Boing Touch Voyage — PS Vita</h1>

<p align="center"><strong>Nokia's classic 3D Bounce adventure, brought to PlayStation Vita.</strong></p>

<p align="center">
  <a href="https://github.com/Lukemcpe/Bounce-Boing-Touch-Voyage-Vita/releases/latest"><img src="https://img.shields.io/badge/Download-VPK-2ea043?style=for-the-badge" alt="Download VPK" /></a>
  <img src="https://img.shields.io/badge/Development-0.24-blue?style=for-the-badge" alt="Development 0.24" />
  <img src="https://img.shields.io/badge/Platform-PS%20Vita-1f6feb?style=for-the-badge" alt="PS Vita" />
  <img src="https://img.shields.io/badge/Renderer-FluxGL-orange?style=for-the-badge" alt="FluxGL" />
</p>

## About

A PS Vita port of [Bounce Boing Touch Voyage](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage), combining the original 2008 N-Gage adventure with the five exclusive Bounce Touch levels. The port uses recompiled game code and a Vita-specific runtime rather than a general-purpose Symbian emulator.

Explore Skybean, Mushroom and Hypnotoid worlds, switch between Bounce's different forms and discover the additional Touch campaign.

## Features

- Hardware-accelerated rendering using FluxGL 1.2.0 beta-test.
- Native 960×544 output option and configurable frame-rate limits.
- Physical controls, configurable button bindings and touch support.
- In-game Port Settings, accessible through SELECT or the game menus.
- Russian, English and other supported game languages, with localized Port Settings.
- Vita-specific geometry, texture, scene and collision optimizations, including worker threads for eligible projection and vertex tasks.
- LiveArea integration and separate Release and Profile builds.

## Download and installation

Download the available VPK from the [Vita releases page](https://github.com/Lukemcpe/Bounce-Boing-Touch-Voyage-Vita/releases/latest).

### Requirements

- Homebrew-enabled PS Vita with VitaShell.
- Installed `libshacccg.suprx`.
- Your own original Bounce Boing Voyage N-Gage game file.

### Installation

1. Install the Release VPK using VitaShell.
2. Create `ux0:data/bounce/` if it does not exist.
3. Copy your original `game.n-gage` into that directory.
4. Launch Bounce Boing Touch Voyage from LiveArea.

The expected game file is 5,957,727 bytes with CRC32 `B98458AD`.

Release and Profile builds share title ID `LKBB00001` and can replace one another while retaining saves and settings. Back up your data before updating.

## Controls

| Action | PS Vita |
| --- | --- |
| Move / steer | Left stick / D-pad |
| Jump / confirm | Cross |
| Change form | Circle |
| Pause | START |
| Port Settings | SELECT |
| Performance capture (Profile only) | L + R + SELECT |

Controls can be adjusted in Port Settings.

## Development status

**Current source version: 0.24 (Wave 2).** The public downloadable release may differ from the development branch.

| Version | Main changes |
| --- | --- |
| 0.24 | Specialized matrix routines, inlined hot arithmetic, accelerated collision getters and paired profiling |
| 0.23 | Reused consecutive textured-triangle setup |
| 0.22 | Batched projections, reduced guest dispatch and accelerated particle loading |
| 0.21 | Localized Port Settings; local collision filtering retained by default |
| 0.18–0.20 | Worker-assisted geometry and projection, native vector math and collision filtering |

Release defaults to 30 FPS. The development goal is consistent 30 FPS, followed by 60 FPS at 960×544 without sacrificing visual quality.

Earlier 0.20 hardware profiling on Skybean 2 recorded 36.96 FPS on average, with a 27.30 ms median and 31.63 ms P95 frame time over 600 frames. This is a scene-specific result, not a guarantee for the entire game. The latest 0.24 optimizations passed host regression checks covering 20 level starts, but their Vita performance still needs hardware validation.

## Screenshots

The following images illustrate the upstream game's content and are not PS Vita captures.

| World map | Exclusive Touch levels |
| --- | --- |
| ![World map](docs/media/worldmap.png) | ![Touch gameplay](docs/media/gameplay_bt.png) |

## Building from source

Use Linux or WSL, VitaSDK and the FluxGL revision documented in [vita/README.md](vita/README.md). The build also requires the portable recompiler outputs and original game inputs described there.

```sh
git clone --branch vita/sync https://github.com/Lukemcpe/Bounce-Boing-Touch-Voyage-Vita.git
cd Bounce-Boing-Touch-Voyage-Vita
export VITASDK=/usr/local/vitasdk
export PATH="$VITASDK/bin:$PATH"
export FLUXGL="$HOME/FluxGL"
python3 vita/prepare.py --check
bash vita/build.sh
```

To build both Release and Profile packages after preparing the dependencies:

```sh
bash vita/build_pair.sh
```

Packages are written under `build/vita/`. See the [Vita developer documentation](vita/README.md) for prerequisites, regression tests, profiling instructions and the detailed changelog.

Vita-specific implementation and patches are isolated under `vita/`. Windows, Linux and Android retain their upstream build paths.

## Reporting issues

Please include the build version, level, graphics settings, CPU/GPU clocks and reproduction steps. For performance reports, a Profile CSV from `ux0:data/bounce/` is especially useful.

[Report an issue](https://github.com/Lukemcpe/Bounce-Boing-Touch-Voyage-Vita/issues)

## Other platforms

For Windows, Linux and Android downloads, visit the [original project's releases](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage/releases/latest).

## Credits

- **Nokia** — original Bounce games.
- **Murad Mirzəyev (Murad101012 / dark_green)** — upstream project direction, testing and curation.
- **LukeMCPE** — PS Vita port, platform integration, optimization and testing.
- **DeepSeek, Muse and Gemini** — contributions to the upstream reverse engineering and multi-platform project, as credited by its author.
- **FluxGL and VitaSDK contributors** — rendering and homebrew development tools.

This is an unofficial fan port and is not affiliated with Nokia or Sony.
