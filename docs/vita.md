# Vita runtime and test notes

## Build

Run on Linux or WSL with Bash, Python 3, the VitaSDK hard-float toolchain
and its zlib, math-neon, vitaShaRK, SceShaccCgExt and taiHEN development
packages. The tested compiler was arm-vita-eabi-gcc 15.2.0. The tested
FluxGL revision was `07d02fe8c9220ef2ccaa1905cf8859730d88ac8c`. Build FluxGL
in place and point `FLUXGL` at the directory containing `libvitaGL.a` and
`source/vitaGL.h`.

The Vita build starts at the portable C output of the existing desktop
recompiler. It does not run the desktop build or install the desktop asset
overrides. The build machine needs the following inputs from the same
release.

- `game.n-gage` and its embedded `build/ngage-parts/part3_Game.sis`
- `build/nrenderer-rebased.dll` at 0x11000000
- `build/recomp/game/` with code*.c, entries.c, recomp.h, functions.h,
  image.txt, imports.tsv, text.bin and data.bin
- `build/recomp/nrenderer/` with the renderer-prefixed code*.c, entries-nr.c,
  recomp.h, functions.h and imports.tsv

Use the following commands at the repository root. The regression test
also needs a host C compiler and zlib development headers.

```sh
export VITASDK=/usr/local/vitasdk
export FLUXGL="$HOME/FluxGL"
python3 tools/armlift/test_vita.py
JOBS=4 tools/build_vita.sh
```

The build regenerates the index and native runtime each time. It reuses
unchanged translation units under build/recomp/vita-obj and vita-obj-nr.
Use `REBUILD=1` when switching compilers or flags. The package is written to
`build/vita/Bounce-Boing-Touch-Voyage-Vita.vpk`. The final step verifies the
ZIP, title ID, SELF magic bytes and exact five-file package manifest.

## First boot and storage

The runtime takes one specific release because the translation units and
their addresses match that executable. The index contains names, offsets,
sizes and renderer relocation positions. The VPK excludes the source
packages, unpacked resources, DLL and guest binary sections.

On a cold start the loader checks the image size and CRC32. It inflates one
record at a time to game.cache.tmp and verifies all 13,812,207 bytes against
CRC32 848E9361 before installing game.cache. The last SIS entry wins for
each of 14 duplicate basenames, matching the desktop flat extraction.
A valid cache permits startup without rereading the image. If verification
fails the original package is required again. Saves live in their own
directory and are never part of cache recovery.

The host comparison on 2026-12-26 checked all 361 indexed files, both
executable sections and the renderer after 896 word relocations. It also
checked warm boot with the source absent, interrupted extraction, truncated
and damaged input and recovery from a truncated or damaged cache.

## First-level crash and host playback

The guest compacted a string from 0x2000E884 to 0x2000E850. The forward
copy in the import handlers used memcpy even when a chunk overlapped in
one page. A damaged collision property name led to a fault at PC 0x64FCC,
LR 0xCF7CC around frame 480. Using memmove for the page chunks preserved
the property name. The backward path still copies in reverse order.

The Linux headless test used the same portable C files, the NGA_NGAGE
loader and the framebuffer shim. It set NGA_WIN_W=960, NGA_WIN_H=544,
NGA_FIXED_TIME=1, NGA_MUTE=1, NGA_TEST_KEY=0x10000, NGA_TEST_KEY_REPEAT=1
and NGA_TEST_GAME_KEY=0x01000000. Starting with a fresh save directory and
ten budget rounds, it created and reopened settings.sav, entered gameplay,
sent four jump presses and reached frame 3149. The run ended at the
configured instruction budget with about 10.94 MiB of guest heap used.
A three-round repeat ended at frame 1218. Neither run measures Vita FPS.

## On-device checks still pending

1. Test cold boot and a relaunch with the same save. Look for the cache
   status and 372 imports in ux0:data/bounce/session.log.
2. Check the 960×544 FluxGL framebuffer, menu text and first level. The
   landscape game surface is 424×240. The display and game coordinates
   have different resolutions.
3. Test physical controls, touch, opening Select while moving, returning
   to play, and audio after pause. The audio thread uses 8 kHz mono PCM.
4. Play past the first level, restart and verify progress. Test later
   levels directly from the original N-Gage data. The desktop Touch map
   and additional levels are absent.
5. Compare the heartbeat logs during level changes. The starting budgets
   are 128 MiB for newlib and 96 MiB within it for the guest heap. The
   guest heap counter excludes host allocations and GPU memory.
