# Bounce Boing Touch Voyage

A native **Linux (x86_64 & ARM)** and **Android (7.0+, arm64-v8a & armeabi-v7a)** port of Nokia's 2008 classic **Bounce Boing Voyage** (N-Gage 2.0) merged with the **5 exclusive levels from Bounce Touch** (Symbian S60 5th Edition), powered by **static ARM32-to-C recompilation** (`armlift`) and an **OpenGL ES 2.0** renderer.

---

## Highlights

- **Static ARM32 Recompilation (Not an Emulator):** Both `Bounce3D.exe` and `NRenderer16_2000afc0.dll` are statically lifted to native C with `tools/armlift/` and compiled directly for the host CPU (`x86_64`, `aarch64`, `armv7l`).
- **Two Games Merged Into One:** All original *Bounce Boing Voyage* worlds plus the 5 exclusive *Bounce Touch* levels integrated directly onto a left-hand World Map branch with floating wooden signs, independent progression, and repaired level geometry.
- **OpenGL ES 2.0 Widescreen HD & High Refresh Rate:** Native 16:9 / arbitrary window resizing, depth-buffered 3D rendering, restored iris circle transitions, 30 / 60 / 120 / VSync / Uncapped FPS modes, and instant switching between **2008 Original** (320×240 software-style) and **2026 Modern** presets.
- **Live Port Settings Menu (`Tab` on PC / pause menu on Android):** Graphics presets, FPS cap, widescreen camera distance, controls, and cheats (all levels & forms, infinite lives/health).
- **Platform-Aware Controls & Tutorials:**
  - **Linux PC:** Keyboard (`WASD` / Arrow keys, `Space` jump, `C` morph, `Tab` Port Settings) + Gamepad support (plus Linux fbdev support for minimal ARM devices such as the Nokia 8000).
  - **Android 7.0+:** Three selectable touch schemes — **Bounce Touch**, **Dual Analog**, and **Gyro Tilt** — with matching tutorial icons and prompts.
- **Expanded Localization:** Includes native **Azerbaijani (`Azərbaycanca`)** and **Uzbek (`O'zbekcha`)** languages with custom bitmap font glyphs alongside the original languages.

---

## Building on Linux

### Prerequisites
- `gcc`, `g++`, `zlib` dev headers (`zlib1g-dev` / `zlib`)
- `python3`
- `cargo` (Rust toolchain for building `tools/armlift`)
- `SDL3` and `OpenGL ES 2.0` dev libraries (`libsdl3-dev`, `libgles2-mesa-dev` / `sdl3`, `mesa`)

### Build & Run
Everything is derived automatically from the included `game.n-gage`, `bounce_touch.sisx`, and `assets/overrides/`:

```bash
./tools/build_linux.sh
./build/recomp/harness --hle --run-imports --quiet-imports --budget 2147483647
```

For fast incremental C harness edits after the first full build:

```bash
./tools/armlift/dev.sh relink
```

---

## Building for Android

Run `./tools/build_linux.sh` first to generate `build/sis-game/`, `build/nrenderer-rebased.dll`, and the lifted C sources under `build/recomp/`, then build the Android APK (`arm64-v8a` + `armeabi-v7a`, `minSdk 24`, `targetSdk 34`):

```bash
ANDROID_HOME=/path/to/android-sdk ./tools/build_android.sh
```

The resulting APK is written to `build/BounceBoingVoyage-android.apk`.

---

## Repository Layout

| Path | Description |
| --- | --- |
| `game.n-gage` | Original *Bounce Boing Voyage* N-Gage 2.0 package |
| `bounce_touch.sisx` | Original *Bounce Touch* Symbian S60 5th Edition SISX package |
| `assets/overrides/` | Custom branding logos, world map signs, and patched level `.hgr` files |
| `tools/armlift/` | Rust ARM32 static recompiler, native C HLE harness (`harness.c`), GLES2 renderer (`gles_renderer.h`), fbdev shim, and app icon |
| `tools/build_linux.sh` | End-to-end Linux build script from clean clone |
| `tools/build_android.sh` | Android APK build script |
| `tools/merge_bounce_touch.py` | Extracts and merges the 5 exclusive *Bounce Touch* levels and World Map branch |
| `tools/repair_hgr.py` | Repairs DRM-damaged `.hgr` scene files from the N-Gage package |
| `tools/add_azerbaijani.py` | Adds Azerbaijani & Uzbek localization and native bitmap font glyphs |
| `android/` | Android Gradle / CMake / SDL3 project and touch control icons |
| `docs/` | Reverse-engineering notes, format specs (`hgr`, `ntx`, `nrenderer`), and architecture docs |

---

## Credits

Ported and enhanced by **Murad Mirzəyev** (`dark_green` on Discord).
