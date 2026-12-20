<p align="center">
  <img src="docs/media/logo.png" alt="Bounce Boing Touch Voyage" width="420" />
</p>

<h1 align="center">Bounce Boing Touch Voyage</h1>

<p align="center">
  <strong>Nokia's beloved 2008 classic <em>Bounce Boing Voyage</em> + the 5 exclusive <em>Bounce Touch</em> levels — merged into one complete HD edition for Linux, Windows, and Android.</strong>
</p>

<p align="center">
  <a href="https://github.com/Murad101012/Bounce-Boing-Touch-Voyage/releases/latest">
    <img src="https://img.shields.io/github/v/release/Murad101012/Bounce-Boing-Touch-Voyage?label=Download%20Latest&color=2ea043&style=for-the-badge" alt="Download Latest Release" />
  </a>
  <img src="https://img.shields.io/badge/Platforms-Linux%20%7C%20Windows%20%7C%20Android-1f6feb?style=for-the-badge" alt="Platforms" />
  <img src="https://img.shields.io/badge/Resolution-1080p%20%2F%204K%20Widescreen-e5b84b?style=for-the-badge" alt="Resolution" />
  <img src="https://img.shields.io/badge/Frame%20Rate-30%20%2F%2060%20%2F%20120%20%2F%20Uncapped-e25c5c?style=for-the-badge" alt="Frame Rate" />
</p>

---

## Why This Project Exists

Back in 2008, Nokia released two versions of 3D Bounce:
- **Bounce Boing Voyage** (N-Gage 2.0) — the full adventure across Skybean, Mushroom, and Hypnotoid worlds.
- **Bounce Touch** (Symbian S60 5th Edition) — a touchscreen edition that cut many Voyage levels, *but added 5 exclusive levels* that never appeared in Boing Voyage.

For years, playing them meant tracking down old Symbian phones or wrestling with slow emulators stuck at 320×240 and 30 FPS.

**Bounce Boing Touch Voyage** preserves both games together in **one complete, native edition** — running directly on modern PCs, handhelds, and phones (even older Android 7.0+ devices) with crisp widescreen HD graphics, smooth high-refresh gameplay, repaired level geometry, and full controller/keyboard/touch support.

---

## 2008 Original vs. 2026 HD Edition

<p align="center">
  <img src="docs/media/compare_wipe.gif" alt="2008 Original vs 2026 HD Split Comparison" width="760" />
</p>

<p align="center">
  <em>Left: Original 2008 4:3 look (320×240, 30 FPS) &nbsp;|&nbsp; Right: 2026 Widescreen HD Edition (1080p+, 60/120/Uncapped FPS)</em>
</p>

| Feature | 2008 Original (N-Gage / Symbian) | Bounce Boing Touch Voyage (2026) |
| --- | --- | --- |
| **Resolution & Aspect** | 240×320 / 320×240 (4:3) | Native widescreen 1080p / 4K, free window resize |
| **Frame Rate** | 30 FPS | 30 / 60 / 120 / VSync / Uncapped FPS |
| **Rendering** | Low-res CPU rasterizer | Hardware-accelerated GPU + instant toggle back to **2008 Original** mode |
| **Content** | Split across two separate games | **Both merged**: full *Boing Voyage* + all **5 exclusive *Bounce Touch* levels** |
| **Controls** | Phone keypad or basic touch | Keyboard, Gamepad, and **3 Android touch modes** (Bounce Touch, Dual Analog, Gyro Tilt) |
| **Languages** | Original European set | Original languages + **Azerbaijani (`Azərbaycanca`)** & **Uzbek (`O'zbekcha`)** |

---

## Screenshots

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/media/worldmap.png" alt="Merged World Map" />
      <br /><strong>Two Games, One World Map</strong><br />
      <sub>Floating wooden signs guide you to the exclusive <em>Bounce Touch</em> branch (left) or the classic <em>Boing Voyage</em> path (right).</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/media/compare_side_by_side.png" alt="2008 vs 2026 Comparison" />
      <br /><strong>2008 Original vs. Modern HD</strong><br />
      <sub>Switch between nostalgic 2008 visuals and crisp modern HD any time from Port Settings.</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/media/gameplay_bt.png" alt="Exclusive Bounce Touch Levels" />
      <br /><strong>5 Exclusive Bounce Touch Levels</strong><br />
      <sub>Repaired ramps and geometry with independent progression unlocked right after Level 2.</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/media/gameplay_boss.png" alt="Hypnotoid World in HD" />
      <br /><strong>Classic Worlds & Bosses Reborn</strong><br />
      <sub>Rubber, Rock, and Beach forms, restored iris transitions, and silky-smooth 60+ FPS action.</sub>
    </td>
  </tr>
</table>

<p align="center">
  <img src="docs/media/port_settings.png" alt="Live Port Settings Menu" width="640" />
  <br /><strong>Live Port Settings Menu</strong> — press <code>Tab</code> on PC (or open from the menu on Android) to switch graphics modes, FPS limits, controls, and fun cheats on the fly.
</p>

> **Launch Trailer / Comparison Video:** Check the [Releases page](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage/releases/latest) for showcase clips alongside the downloads.

---

## Downloads

Grab the ready-to-play build for your device from the [**Latest GitHub Release**](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage/releases/latest):

| Platform | Architectures | Package |
| --- | --- | --- |
| **Linux (Desktop / GPU)** | x86_64 (64-bit), x86 (32-bit), ARM64, ARM32 (`armhf`), RISC-V 64 | Ready-to-run `.tar.gz` — extract and launch `./BounceBoingTouchVoyage` |
| **Linux (No-GPU / Terminal `fbdev`)** | ARM32 (`musl`, e.g. postmarketOS / Nokia 8000) | `BounceBoingTouchVoyage-linux-arm32-fbdev-musl.tar.gz` — zero GPU/SDL dependencies, renders straight to `/dev/fb0` |
| **Windows** | 64-bit (`x64`) & 32-bit (`x86`) | Ready-to-run `.zip` — extract and double-click `BounceBoingTouchVoyage.exe` |
| **Android** | **Universal APK** (`arm64-v8a`, `armeabi-v7a`, `x86_64`, `x86` — Android 7.0+) | Install `BounceBoingTouchVoyage-android-universal.apk` |

*(Linux builds require SDL3 and OpenGL ES 2.0 / Mesa drivers; Windows builds bundle `SDL3.dll` and run on standard OpenGL.)*

---

## Controls

### PC (Linux & Windows)
| Action | Keyboard | Gamepad |
| --- | --- | --- |
| **Move / Steer** | `WASD` or Arrow Keys | Left Stick / D-Pad |
| **Jump / Confirm** | `Space` / `Enter` | `A` |
| **Change Form** (Rubber / Rock / Beach) | `C` | `B` |
| **Pause / Back** | `Esc` | `Start` / `Back` |
| **Port Settings** | `Tab` | Menu / `Tab` |

### Android (7.0+)
Choose your favorite touch scheme directly in-game (with matching on-screen tutorials):
1. **Bounce Touch** — Authentic swipe-and-tap controls inspired by the original *Bounce Touch*.
2. **Dual Analog** — Responsive virtual stick + jump/morph buttons.
3. **Gyro Tilt** — Tilt your phone to roll Bounce with customizable sensitivity & deadzones.

---

## Building From Source (Optional)

Everything needed to rebuild the game (`game.n-gage`, `bounce_touch.sisx`, and custom overrides) is included in this repository.

- **Linux:** `./tools/build_linux.sh` (requires `gcc`, `g++`, `zlib`, `python3`, `cargo`, `SDL3`, and `GLESv2`).
- **Android Universal APK:** run `./tools/build_linux.sh` first, then `ANDROID_HOME=/path/to/android-sdk ./tools/build_android.sh`.

---

## Community & Languages

Want to see your native language added to **Bounce Boing Touch Voyage**? Open an issue or reach out — community translations are very welcome!

## Credits

Most of the heavy lifting, reverse engineering, porting, graphics, bug fixes, and multi-platform engineering behind **Bounce Boing Touch Voyage** was accomplished by:

- **DeepSeek**
- **Muse**
- **Gemini**

Directed, tested, and curated by **Murad Mirzəyev** — Discord: `dark_green`.
