# Bounce Boing Voyage for PS Vita

This test build runs the N-Gage version of *Bounce Boing Voyage* using the
[upstream project's](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage)
static ARM recompilation and high-level emulation. The Vita target uses FluxGL
and VitaSDK. The five extra *Bounce Touch* levels from the separate SISX are
outside this build.

**0.03 RU diagnostic build** uses [FluxGL v1.2.0-beta-test](https://github.com/rivalzigzack/FluxGL/releases/tag/v1.2.0-beta-test)
in CACHED mode. The game starts in Russian with default settings. English
remains available in the language menu. The Select overlay is in Russian.

**Campaign limit** — Skybean 2 fails to load on the supported image.
Confirming it on the map now displays a warning and keeps the map open.
This build cannot complete the campaign. The first level and the map guard
passed host tests. Vita performance and stability still need device testing.

Open Select to see used, total and free VRAM inside the FluxGL pool.
The [diagnostics guide](docs/vita.md#003-memory-diagnostics) explains how
to compare this with system CDRAM and texture sizes in session.log.

## Installation

1. Check that `ur0:data/libshacccg.suprx` is installed for FluxGL.
2. Install `Bounce-Boing-Touch-Voyage-Vita-0.03-RU-VRAM.vpk` with VitaShell. The title ID is
   `LKBB00001`.
3. Create `ux0:data/bounce/` and copy your original N-Gage package there as
   **`ux0:data/bounce/game.n-gage`**. This build supports the 5,957,727-byte
   image with CRC32 `B98458AD`. Leave about 30 MiB free for cache creation
   and recovery.
4. Start **Bounce Boing Voyage** from LiveArea. The first launch extracts the
   data automatically. No manual unpacking or SISX file is required.

To update 0.01 or 0.02, install the VPK over the existing app. Keep the original
image, cache and saves. The supplied 0.03 RU VPK includes Russian text, Cyrillic glyphs,
LiveArea graphics, application metadata, runtime tables and executable.
The installer never writes to the original image. Keep it on the card so the
port can rebuild a damaged cache. If startup fails, copy the most recent
`ux0:data/bounce/session.log` before starting again. To force extraction,
close the game and delete only `ux0:data/bounce/game.cache`. Progress and
port settings live in `ux0:data/bounce/saves/`.

## Controls

| Vita input | Default action |
| --- | --- |
| D-pad or left stick | Move and steer |
| Right stick horizontal | Turn |
| Cross | Jump or confirm |
| Square | Change form |
| Circle | Back in menus, change form in play |
| Start | Pause or resume |
| Select | Open or close port settings |
| L and R | Switch settings tabs |
| Front touchscreen | Menu taps and drag controls |

## Building and testing

See [the Vita build notes](docs/vita.md) for dependencies, required generated
files, optional local artwork, tests and hardware checks. With those inputs available, run
`tools/build_vita.sh` from the project root.

## Credits

- Murad Mirzəyev and contributors — [original recompilation project and renderer](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage)
- [Lukemcpe](https://github.com/Lukemcpe/Bounce-Boing-Touch-Voyage-Vita) — PS Vita port
- [FluxGL](https://github.com/rivalzigzack/FluxGL) and [VitaSDK](https://vitasdk.org/) — Vita graphics and platform libraries
- Nokia and Rovio Entertainment — original game
