# Bounce Boing Voyage for PS Vita

This test build runs the N-Gage version of *Bounce Boing Voyage* using the
[upstream project's](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage)
static ARM recompilation and high-level emulation. The Vita target uses FluxGL
and VitaSDK. The five extra *Bounce Touch* levels from the separate SISX are
outside this build.

**Test status** — The VPK builds and the host smoke test reaches the first
level. Rendering, controls, audio, performance and progression on a PS Vita
still need a hardware test.

## Installation

1. Check that `ur0:data/libshacccg.suprx` is installed for FluxGL.
2. Install `Bounce-Boing-Touch-Voyage-Vita.vpk` with VitaShell. The title ID is
   `LKBB00001`.
3. Create `ux0:data/bounce/` and copy your original N-Gage package there as
   **`ux0:data/bounce/game.n-gage`**. This build supports the 5,957,727-byte
   image with CRC32 `B98458AD`. Leave about 30 MiB free for cache creation
   and recovery.
4. Start **Bounce Boing Voyage** from LiveArea. The first launch extracts the
   data automatically. No manual unpacking or SISX file is required.

The VPK contains the executable, application metadata and runtime tables.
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
files, tests and hardware checks. With those inputs available, run
`tools/build_vita.sh` from the project root.

## Credits

- Murad Mirzəyev and contributors — [original recompilation project and renderer](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage)
- [Lukemcpe](https://github.com/Lukemcpe/Bounce-Boing-Touch-Voyage-Vita) — PS Vita port
- [FluxGL](https://github.com/rivalzigzack/FluxGL) and [VitaSDK](https://vitasdk.org/) — Vita graphics and platform libraries
- Nokia and Rovio Entertainment — original game
