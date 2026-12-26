# Vita runtime and test notes

## Build

Run on Linux or WSL with Bash, Python 3, the VitaSDK hard-float toolchain
and its zlib, math-neon, vitaShaRK, SceShaccCgExt and taiHEN development
packages. The tested compiler was arm-vita-eabi-gcc 15.2.0. The tested
FluxGL revision is `v1.2.0-beta-test`
(`2f7faaa1be16845b3f42d87e174d96d9c85572c1`). Build FluxGL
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
also needs a host C compiler and zlib development headers. The first build
of the Cyrillic font strips requires pkg-config, Cairo development files
and DejaVu Sans Bold on the host.

```sh
export VITASDK=/usr/local/vitasdk
export PATH="$VITASDK/bin:$PATH"
export FLUXGL="$HOME/FluxGL"
# In a clean checkout of the tag above
make -C "$FLUXGL" -B -j4 LEGACY_SHARK=1 FLUX_PROFILER=1 VGL_REVISION=2f7faaa
python3 tools/armlift/test_vita.py
JOBS=4 tools/build_vita.sh
```

The build regenerates the index and native runtime each time. It reuses
unchanged translation units under build/recomp/vita-obj and vita-obj-nr.
Use `REBUILD=1` when switching compilers or flags. The package is written to
`build/vita/Bounce-Boing-Touch-Voyage-Vita-0.03-RU-VRAM.vpk`. The final step verifies
ZIP integrity, title ID, version, SELF header, the LiveArea references,
indexed PNG headers and the exact file manifest. The linker script reserves
8 KiB ahead of .init_array for the VitaSDK import and module records.

## Local artwork

The source branch excludes the PNGs. The supplied 0.03 RU VPK includes
all four. A clean source build uses the default LiveArea unless local
artwork is available. Put indexed 8-bit PNGs under vita/sce_sys or point
VITA_ART_DIR to a local sce_sys directory. Supply all four files together.

| Path relative to sce_sys | Size |
| --- | --- |
| icon0.png | 128×128 |
| pic0.png | 960×544 |
| livearea/contents/bg.png | 840×500 |
| livearea/contents/startup.png | 280×158 |

## Russian resources

The packer reads vita/ru/strings.txt and generates the translation directory
with tools/armlift/vita_ru.py. The checker compares all 143 entries and
placeholder tokens against the game. Russian occupies the default slot.
English moves to slot 7 and slots 1 through 6 stay in place. The game and
Select overlay use separate fonts. The build generates two ignored .glyphs files with Cyrillic
rows and metrics only. To regenerate them with Cairo and DejaVu Sans Bold,
run the following from the project root.

```sh
mkdir -p tmp
cc -O2 tools/armlift/vita_font.c -o tmp/vita_font $(pkg-config --cflags --libs cairo)
tmp/vita_font
python3 tools/armlift/test_vita.py
```

Each warm boot applies the extension to private read buffers. The host test
compares all 361 records through both reader builds, including the five
localized buffers, and verifies that the on-disk cache is unchanged.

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

## 0.02 regression results and limit

On the previously supported cache (13,812,207 bytes, CRC32 848E9361),
selecting D_skybean02 reached a guest material error followed by a null
write at PC 0x64FCC, LR 0xCF648. It reproduced on the host. The map guard
suppresses confirmation of that node for this cache only. The overlay
reports the error for 3.5 seconds. The level still cannot be played.
The guard does not replace the scene, advance progress or rewrite the save.

With a level-two save, a three-round run stayed on the map across four
confirmations and reached 944 frames. The save compared byte for byte. In another run, pressing Up after the warning selected Skybean 1, which loaded and accepted four jumps.
The clean four-round run reached 1,479 frames and four jump presses.
Both ended at the configured budget. These are host functional checks.

The port copies file data per guest page and uses index sizes for unchanged
assets. It batches adjacent font pixels and skips empty overlay runs.
FluxGL uses the CACHED profile. The session log excludes time paused in
Select from FPS estimates. The FluxGL line reports framebuffer size,
triangle and sprite counts, mean swap time in milliseconds, mean draw
calls per frame and shader compiles over the sample. Swap time includes
synchronization and does not measure total GPU work.

## 0.03 memory diagnostics

In Select, VRAM shows used, total and free MiB in the FluxGL VRAM pool.
A dash marks an unavailable or inconsistent sample. FluxGL requests the
available CDRAM at initialization. The 24 MiB threshold passed to
`vglInitExtended` applies to ordinary RAM. This build leaves both thresholds
and the renderer profile unchanged.

Look for `VRAM event=` in session.log. Samples cover framebuffer creation,
menu entry and exit, each second in Select, map confirmation, regular
gameplay heartbeats and guest faults. Read free_kib alongside
system_cdram_free_kib. The former is free inside the pool and the latter
counts unassigned system CDRAM. A sample_peak_kib value is the highest
observed use and can miss short spikes. Texture counts in KiB are logical
RGBA payload sizes. They omit padding and may span different memory pools.
GL_OUT_OF_MEMORY indicates a GL allocation error since the last sample.
A zero error value cannot rule out all memory problems.

The 0.03 diagnostic build keeps the Skybean 2 guard. On the original
release the requested scene path names a protected container and the flat
asset index resolves a different entry with the same basename. The current
runtime lacks support for loading the protected scene. The fault on the
flat entry reproduced in the software-only host, independently of FluxGL.
No fix for campaign progression is included.

## On-device checks still pending

1. Test cold boot and a relaunch with the same save. Look for the cache
   status and 372 imports in ux0:data/bounce/session.log.
2. Check the 960×544 FluxGL framebuffer, menu text and first level. The
   landscape game surface is 424×240. The display and game coordinates
   have different resolutions.
3. Test physical controls, touch, opening Select while moving, returning
   to play, and audio after pause. The audio thread uses 8 kHz mono PCM.
4. Finish the first level and verify the map warning for Skybean 2.
   Select the first level again, quit and reopen the save. Check the
   Russian menu, tutorial and button prompts after changing a binding.
5. Compare the heartbeat logs during level changes. The starting budgets
   are 128 MiB for newlib and 96 MiB within it for the guest heap. The
   guest heap counter excludes host allocations and GPU memory.
