# Bounce Boing Touch Voyage — PS Vita

Unofficial PlayStation Vita port of [**Bounce Boing Touch Voyage**](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage) — Nokia's 2008 classic *Bounce Boing Voyage* (N-Gage 2.0) merged with the 5 exclusive *Bounce Touch* (Symbian S60v5) levels, statically recompiled from ARM32 to native C and rendered on GPU.

> **Upstream project:** All reverse engineering, static recompilation (`armlift`), `NRenderer16` GLES2 replacement, and *Bounce Touch* level merge were created by **Murad Mirzəyev** and contributors in [`Murad101012/Bounce-Boing-Touch-Voyage`](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage).
>
> **No game files included:** This repository does **not** redistribute `game.n-gage` or `bounce_touch.sisx`. Supply your own legally obtained game data under `ux0:data/bounce/`.

## Features

- Native ARMv7 Cortex-A9 execution (no Symbian emulator overhead)
- Hardware-accelerated 3D rendering via [**FluxGL**](https://github.com/rivalzigzack/FluxGL) (`vitaGL` / `libSceGxm`) at 960×544
- Full *Bounce Boing Voyage* campaign + 5 exclusive *Bounce Touch* levels
- Lightweight header-only SDL3/GLES2 compatibility shim (`vita/include/`) over VitaSDK
- Physical controls (D-pad, analog sticks, buttons) and front touchscreen support

## Status (WIP)

- [x] `armlift` static recompilation of `Bounce3D.exe` (42 C files) and `NRenderer16_2000afc0.dll` (31 C files)
- [x] Cross-compilation to PS Vita ARMv7 (`arm-vita-eabi-gcc`)
- [x] Minimal `vita/include/SDL3/SDL.h` and `vita/include/GLES2/gl2.h` shim compiling `harness.c` + `gles_renderer.h`
- [ ] First live hardware test & shader verification on PS Vita
- [ ] Audio output (`sceAudioOut`)
- [ ] Fix missing completion stars above *Bounce Touch* levels (upstream issue)

## Controls (PS Vita)

| Vita Input | Action |
|---|---|
| D-Pad / Left Stick | Move / Steer |
| Right Stick | Camera turn |
| Cross (`X`) | Jump / Confirm |
| Square (`□`) | Change Form (Rubber / Rock / Beach) |
| Circle (`○`) | Back / Cancel |
| Start | Pause / Resume |
| Select | Port Settings |
| Front Touchscreen | Touch / Menu pointer |

## Installation

1. Install `Bounce-Boing-Touch-Voyage-Vita.vpk` via VitaShell (`TITLE_ID`: `LKBB00001`).
2. Copy the extracted game assets (`build/sis-game/` contents derived from your own `game.n-gage` and `bounce_touch.sisx`) to `ux0:data/bounce/`.
3. Make sure `libshacccg.suprx` is installed in `ur0:data/` (required for runtime shader compilation via FluxGL / `vitaShaRK`).
4. Launch **Bounce Boing Touch** from LiveArea.

## Building From Source

### Requirements
- [VitaSDK](https://vitasdk.org/) (`VITASDK=/usr/local/vitasdk`)
- [FluxGL](https://github.com/rivalzigzack/FluxGL) built at `$HOME/FluxGL/libvitaGL.a`
- Rust (`cargo`) for building `tools/armlift` (one-time host build)
- Python 3
- Your own `game.n-gage` and `bounce_touch.sisx` placed in the repository root

### Build Steps

1. Extract assets and generate the lifted C sources using `tools/build_linux.sh` steps 1–7 (stopping before the host SDL3 link).
2. Compile the lifted C objects (`build/recomp/vita-obj-nr/` and `build/recomp/vita-obj/`) and `tools/armlift/harness.c` with `arm-vita-eabi-gcc` using `-O1` (or `-O2`), `-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard`, and `-Ivita/include -I$HOME/FluxGL/source`.
3. Link against `$HOME/FluxGL/libvitaGL.a` and VitaSDK stubs (`-lSceShaccCgExt -lSceShaccCg_stub -lvitashark`), then pack `eboot.bin` and `param.sfo` (`TITLE_ID=LKBB00001`) into `Bounce-Boing-Touch-Voyage-Vita.vpk`.

## Credits

- **Original port & recompilation pipeline:** [`Murad101012/Bounce-Boing-Touch-Voyage`](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage)
- **PS Vita port:** [Lukemcpe](https://github.com/Lukemcpe/Bounce-Boing-Touch-Voyage-Vita)
- **Vita GPU backend:** [FluxGL](https://github.com/rivalzigzack/FluxGL) / VitaSDK
- **Original games:** Nokia / Rovio Entertainment (2008)
