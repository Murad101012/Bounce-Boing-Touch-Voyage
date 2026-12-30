# PlayStation Vita

All tracked Vita changes live here. Windows, Linux and Android keep their
existing build commands and dependencies. No Vita SDK or patches are loaded
by those builds. This integration starts at Murad101012 master 16acb86.

## Working together

Keep cross-platform fixes in the existing shared sources. A Vita build reads
the checkout's current harness and GLES renderer and applies the two patches
under vita/patches to private copies in build/vita/runtime. Generated ARM
code is also adapted on private copies. Never edit the generated copies.

After updating the shared branch, run `python3 vita/prepare.py --check`
from the root. It needs Git and Python 3.10+ only. If a patch no longer fits,
the Vita build stops. The Vita maintainer updates that patch and tests on
hardware. Other platforms can ship independently. A clean patch application
does not guarantee unchanged semantics. Verify input, saves, frame timing,
menu rendering and both campaigns after runtime changes.

Changes to the lifter, seeds or game inputs require regenerating the portable
C and rebuilding objects. Desktop-specific texture overrides and menu options
are not automatically packaged. Review asset changes separately in touch_pack.py
and the loader. Promote a portable optimization to shared code in a separate
review, then remove the corresponding Vita patch hunk.

## Build from the repository root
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
python3 vita/tools/test_vita.py
JOBS=4 vita/build.sh
```

The build regenerates the index and native runtime each time. It reuses
unchanged translation units under build/recomp/vita-obj and vita-obj-nr.
Use `REBUILD=1` when switching compilers or flags. The package is written to `build/vita/`.

On a clean Linux checkout, the existing `bash tools/build_linux.sh` pipeline
can generate the portable inputs first. It also builds the desktop version
and requires its dependencies. With those inputs available, only
`bash vita/build.sh` is needed. The default Touch pack also uses
`bounce_touch.sisx`. For profiling use `PROFILE=1 bash vita/build.sh`.

Host checks after generating desktop objects in build/recomp/obj and obj-nr
(or host-obj and host-obj-nr):

```sh
python3 vita/tools/test_isolation.py
python3 vita/tools/test_vita_overlay.py
python3 vita/tools/test_vita_profile.py
python3 vita/tools/test_vita_ui.py
bash vita/tools/test_vita_menu.sh
bash vita/tools/test_vita_math.sh
```

## 0.24 · Wave 2 scene math

The Vita build now specializes three matrix routines, inlines arithmetic
in ten hot functions and accelerates three collision getters. Set
`BBV_MATH24=0` for the previous path. Run `bash vita/build_pair.sh` to
build Release and Profile. Release retains the 30 FPS default.

On Profile, select Custom 960×544 at 60 FPS and press L + R + SELECT
on Skybean 2. After 32 warm-up frames, math_trial alternates 1,2,2,1.
Both paths keep 0.23 draw reuse enabled. Run
`python3 vita/tools/analyze_vita_profile.py profile-0001.csv` to compare
matched frames. Gap fields identify the surrounding phases and first
and last observed dispatches. Direct calls can remain invisible.

Host checks covered 30,000 matrix cases, 12,288 getter cases and 360
ticks on each of 20 level starts. Budgets, triangle counts, heap use
and saves matched the 0.22 host baseline. Vita timing remains unverified.

## 0.23 · Wave 2 consecutive textured triangles

The Vita renderer now reuses the setup of the previous textured triangle
in an open batch. The fast path requires an unchanged 72-byte renderer
descriptor, active texture and filter, frame stamp, viewport, camera,
perspective mode and depth bias. It reloads the vertex indices, vertex data
and object offsets every time. A changed input, unsuitable projection,
page boundary or full batch returns to the previous path. Both paths keep
guest counters, texture LRU, vertex order, UVs and worker queue order.
The Release build uses the new path and retains the 30 FPS default.
Build with `BBV_DRAW_RUN=0 bash vita/build.sh` to disable this shortcut.

### Device comparison

Install the Profile package and use Custom, 960×544 and 60 FPS for the
measurement. Keep the CPU/GPU clocks and save fixed. Start with a still
camera on Skybean 2. Tap L + R + SELECT once and wait for 600 frames.
Repeat while moving on Touch 1. Check signs, pupils, texture transitions,
clipped triangles and the camera in both campaigns. Analyze the CSV with
`python3 vita/tools/analyze_vita_profile.py path/to/profile-0001.csv`.

The default Profile build warms up for 32 ticks and then tests adjacent
frames in ABBA order. A (draw_trial=1) uses the previous setup. B (=2)
enables reuse. The draw_hits count includes successful reuse only. The
controller, camera and game keep running. No profile recording means the
new path stays enabled. The affinity and collision experiments disable
this trial to avoid changing two variables at once.

The analyzer rejects incomplete blocks, scene or mode changes, uploads
from game asset reads, shader compilation, invalid driver samples,
fewer than 30 fast triangles and over 10% variation in triangle or draw
counts (with one count tolerance). It reports full frame time separately
from geometry plus texture time, whose profiling scopes are exclusive.
Both paths retain an equivalent texture timing interval. Check repeated
runs for lower median and stable P95. Disable the shortcut on a visual
difference or a reproducible regression. The mixed Profile FPS alone
cannot measure the full Release gain.

### Checks and limits

- On the 0.21 Skybean 2 recording, excluding 30 warm-up frames gave
  570 samples, median 28.750 ms and P95 32.891 ms. Median worker wait was
  0.149 ms. Repeated renderer state was a more frequent target.
- `python3 vita/tools/test_draw_run.py` compares the staged submitter with
  reuse disabled and enabled. The test mocks GL and the texture miss path.
  It checks the exact vertex stream, view, state, LRU, counts, fallback
  and pending work. It includes 25,000 synthetic submissions and 25,000
  with mutations such as camera or filter changes and page crossings.
- Local host replays also supplied the first 25,000 eligible single
  triangles per level. Each record contained the tick, 18 little-endian
  words starting at NRenderer+4 and three eight-word indirect vertices.
  Camera inputs were controlled by the test. Files stay local. Use
  `python3 vita/tools/test_draw_run.py local-records.bin bench` to time
  208 batches with GCC 14.2, -O2 and FP contraction off. Each batch
  repeats the inputs eight times. Discard the first eight batches to
  leave 100 adjacent pairs per level.

| Host workload | Reused / 25,000 | A/B median ms per 200k inputs | A/B P95 ms | B faster |
|---|---:|---:|---:|---:|
| Skybean 2 | 23,846 | 15.046 / 9.018 | 20.408 / 15.170 | 88/100 |
| Touch 1 | 23,249 | 19.478 / 12.104 | 26.871 / 20.700 | 94/100 |
| Hypno 2 | 23,152 | 16.597 / 11.104 | 21.987 / 16.339 | 94/100 |

Both ARM packages built with VitaSDK GCC 15.2 and FluxGL 1.2 beta-test.
The reuse record takes 152 bytes in the ARM ELF. The host results cover
CPU preparation on selected submissions. Actual Vita FPS, visual output
and frame pacing require hardware checks.

## 0.22 · Wave 2 scene and particle work

Build the two packages in sequence. The same title ID (LKBB00001) lets
the two builds replace one another and reuse the same save and settings.

```sh
bash vita/build_pair.sh
# Optional, to put both builds in the Windows Downloads folder from WSL
BBV_RELEASE_DIR=/mnt/c/Users/your-name/Downloads/BBV-Vita bash vita/build_pair.sh
```

The default pair directory is `build/vita/BBV-Vita/`. Older versions stay
there. The script checks the profiler symbols in each ELF, the SFO and
package contents. Only eboot.bin should differ. Single builds still use
`bash vita/build.sh` or `PROFILE=1 bash vita/build.sh`.

- Release starts at 30 FPS on a clean install and applies 30 FPS when
  selecting either graphics preset. It has no CSV profiler or session log.
  A saved custom FPS selection survives an update.
- Profile records a CSV on L + R + SELECT. For comparison with 0.21, use
  Custom, 960×544, 60 FPS, the same clock settings and save, and collect
  the first pickup during a 600-frame capture on Skybean 2. Compare
  `frame_us`, `arm_a36c0_us`, `lr29_2a0e4_us` and `hle_slow_us` with
  `pickup_hits`. Check the new `triangle_batches`, `material_pairs` and
  `state_hits` counts. Repeat on Touch 1. Check the first effect, clipped
  geometry, scene transitions, the settings menu and audio on hardware.
- To share an update that uses an existing local installation package,
  run `python3 vita/tools/pack_pair.py build/vita/BBV-Vita/*0.23-Release.vpk bbv23.pyz`.
  Run the resulting file with Python 3 in the repository root. It searches
  beside itself and in the build directories, or accepts a source VPK as
  its argument. It checks sizes and SHA-256 before reusing any resources.
  Packages assembled from the 0.20, 0.21 and 0.22 Profile builds matched
  all 17 entries of each 0.23 VitaSDK build. The updater creates BBV-Vita
  beside itself and keeps existing packages with different contents intact.

### What changed

- The first pickup in the 0.21 recording took 45.161 ms on frame 156.
  Its 2A0E4 group used 13.487 ms, including a short asset read (59 µs).
  The entire 600-frame run averaged 35.42 FPS with a 28.549 ms median,
  32.767 ms P95 and 23 frames over 33.33 ms. The 29F8C and 29F28 spikes
  on other frames still need separate investigation.
- Four common libc operations now share implementations between fast and
  traced dispatch. The 6DA88 loop scans a bounded comment prefix directly
  and keeps the last byte on the guest path. On the scripted Touch 1
  pickup the slow imports under 2A0E4 dropped from 2,866 to 48. Guest
  budget consumption stayed at 406,267. Hypno 2 also retained its
  original 412,587 cost. No particle file was changed.
- A36C0 averaged 4.288 ms in the 0.21 capture. The three projections
  share one register synchronization at A3790. Each still uses the same
  clip, worker and fallback logic. A native 78808 expands 3×4 transforms.
  83AB0 checks two live virtual accessors and 9BC90 skips redundant state
  updates. Both shortcuts defer to dispatch across input pump boundaries.
  BBV_SCENE=0 disables these scene shortcuts and the comment scan.
- The host replay used the same save and 360 scripted ticks on each of
  20 level starts. Guest budgets, triangle counts, heap use and saves
  matched 0.21. In two ABBA runs per level on the CPU-only host, median
  main thread time went from 3.846 to 2.730 ms on Touch 1 and from 2.383
  to 2.321 ms on Skybean 2. Run-to-run noise was large. Skybean 2 mean
  time was essentially unchanged. The host uses a triangle counter in
  place of the device renderer. These times cannot predict Vita FPS.

Run `bash vita/tools/test_vita_math.sh` to compare 10,000 projection groups
and 16,000 matrix expansions, including aliased data and short budgets.
Run `python3 vita/tools/test_vita_profile.py` to check counter reset and CSV
export. Revert a path that changes the output or consistently increases
frame time on the same device and route.

## 0.21 · Localized Port Settings and Wave 2 results

Choose the language under Options → Language. Open Port Settings from the
main menu, pause menu or SELECT. Both the command 47 caption and the overlay
follow the game. Check graphics, cheats, controls, button rebinding and
cancellation after a language change. Repeat after relaunch. Leave the
existing cache, save and port_settings.cfg in place.

- The default Vita layout keeps Russian at ID 0 and English at 101. French,
  Italian, German, Spanish, Simplified Chinese and Traditional Chinese retain
  IDs 1, 3, 2, 4, 20 and 73. Legacy lang=0 keeps the seven original languages
  with English at 0. This setting selects the boot layout only.
- The loader splices MI_MAIN_NGAGE (index 17) on read. The seven captions
  come from PORT_SETTINGS_BY_ID in the shared desktop localization tool.
  Both Chinese captions are “Port Settings” as upstream. The overlay itself
  uses Chinese. The Russian translation comes from vita/ru/strings.txt.
- The live locale is read at [0x00400088]+0x9C (D272C/D2734). The settings
  record at +0x70 can retain a rejected system locale such as 0x40004 after
  the game has fallen back to ID 0. The guest loader at 51840 indexes an
  array by ID. The Vita-only copy of code012.c reserves 102 offsets instead
  of 74 at 517F0/517F4 to fit ID 101, adding 112 bytes per allocation.
- Edit vita/ui/labels.txt to translate the overlay. Normal builds use the
  checked-in bitmap subset and require no extra font tools. For new glyphs
  run `python3 vita/tools/vita_ui.py --bake /path/to/NotoSansCJK-Bold.ttc`
  with Pillow and Noto Sans CJK 2.004. Keep the font license in the VPK.
  The graphics path uploads a 512×256 RGBA atlas (512 KiB) on first use,
  then submits one quad per visible character with the existing 2D shader.
  If the allocation fails the same masks can be drawn with rectangle spans.
- A host check of the guest loader returned all eight captions, the legacy
  English caption and the Russian fallback for unknown ID 999. The mock GL
  test covered 144 overlay states in a single process. Twenty scripted level
  starts ran for 360 gameplay ticks each and matched 0.20 guest budgets,
  submitted triangle counts and saves. GPU rendering, real input and frame
  times still require a device test.

Skybean 2 at 960×544, mode 1, 600 frames per recording

| Build | FPS | Median | P95 | Max | Over 33.33 ms |
|---|---:|---:|---:|---:|---:|
| 0.19 | 36.05 | 27.83 ms | 33.86 ms | 43.70 ms | 34 |
| 0.20 | 36.96 | 27.30 ms | 31.63 ms | 48.72 ms | 12 |

The routes differed. The median collision time increased by 66 µs with
the speculative worker in 224 matched adjacent pairs within 0.20. Only
52 pairs favored it. The median frame difference was +113 µs. Local
native filtering now runs by default. Mesh, vertex and pixel jobs continue.
The main thread ran for an estimated 99.6% of wall time during this capture.
The worst frame (#166) spent 12.48 ms in the 2A0E4 group. Frames 173–180
all exceeded 33.33 ms while guest_other grew. These are separate follow-up
targets. The timer groups do not identify a single cause.

## 0.20 · Wave 2 · Collision filtering

The 0.19 Skybean 2 recording averaged 36.05 FPS over 600 frames. During
frames 330–344 the 29F8C timer averaged 8.38 ms. During frames 399–407
the largest contributor was guest_other at 9.44 ms. The two spikes need
separate measurements.

The path from the 29F8C return site through 49670 and 20D40 reaches
20098. Its 20444 loop tests a 12-byte bounding sphere per triangle.
The Vita build scans consecutive misses with wrapping 32-bit arithmetic.
The integer square root comparison uses a squared positive bound.
Each rejected iteration consumes 43 or 116 guest instructions. The last
iteration and the last 1FF08 call are replayed through generated code.
A partial-budget test showed that the next exit can spill only dirty
registers and rely on the last call for the rest of the saved context.

Lists of 96–512 triangles can use the existing last worker, normally on
CPU2. It receives a private snapshot of the second half and reports runs
of rejected candidates. Main checks current data and query bytes before
accepting results. Late results, busy workers, unmapped pages and failed
posts leave the local path available. Contact resolution stays ordered
on the main thread. No changes to clock, affinity or shared platform code.

For a surviving candidate, 20504–20650 combines nine signed conversions,
two edge differences and a cross product. The helper reserves nine import
ticks without crossing an input pump, maintains saved registers and stack
scratch, and consumes 154 instructions. A changed function signature,
short budget or unsafe mapping retains the original path.

Build with `PROFILE=1 bash vita/build.sh`. Add `BBV_COLLISION_JOBS=1`
to opt into the worker comparison, or `BBV_COLLISION=0` to disable both
collision shortcuts. The jobs also require `BBV_MESH=1` (default).
Capture the same route in Skybean 2 with L + R + SELECT and compare
the median, P95 and frames over 33.33 ms at the same clock settings.
Use `python3 vita/tools/analyze_vita_profile.py FILE`.

During a Profile recording with collision jobs enabled, the queue switches
between local and worker-enabled filtering in a repeating ABBA order.
The opt-in queue stays enabled between recordings. The release build has no trial.
The `sweep_trial` field records 1 for local, 2 for worker enabled and 0
when the experiment is off. The affinity test and builds without collision
jobs do not alternate. Projection and pixel workers keep their usual policy.

The analyzer compares disjoint adjacent pairs from the same scene. It
rejects gaps and large changes in triangle, draw, dot, candidate, call
and face counts. Pairs are kept even if the worker missed the deadline.
A negative median difference favors enabling the worker. Compare both
collision time and full frame time. The overall FPS covers both modes.

* `collision_us`, `collision_calls` and `collision_peak_us` measure
  completed 20098 calls inside 29F8C. Time is already in its parent.
* `sweep_total` counts candidates in eligible lists. `sweep_skipped`
  counts native rejections. `sweep_worker` is the subset accepted from
  the worker. `sweep_queued` includes speculative work that may be late.
  `faces_native` counts fused setups. Add twice this count to
  `vector_calls` when comparing the edge workload with 0.19.
* `other_gap_us` measures the largest interval within guest_other between
  dispatch samples or phase boundaries. `other_from` and `other_to`
  are sample addresses, with zero for a boundary. The interval can
  include unsampled functions and preemption. Neither endpoint identifies
  a culprit by itself.

After building host objects, run `python3 vita/tools/test_collision.py`,
`python3 vita/tools/test_wave18.py` and `python3 vita/tools/test_vita_profile.py`.
Headless replays of 360 gameplay ticks at each of 20 level starts matched
0.19 budgets, triangle counts, heap cursors and save bytes. The Skybean 2
run rejected 190,380 of 199,271 candidates through the native path between
ticks 1 and 360. Worker utilization varied with host load. Check frame
time and contact behavior on hardware before promoting the build.

## 0.19 · Wave 2 · Projection and collision math

Keep the same clock settings, camera route and FPS mode across captures.
Build with `PROFILE=1 bash vita/build.sh`. To measure the early projection
queue separately, repeat with `BBV_MESH=0 PROFILE=1 bash vita/build.sh`.
Both commands produce the same filename. Save the first VPK before
rebuilding. The 0.18 texture-coordinate jobs have their own switch.
There is no change to clocks, affinity, the simulation step or shaders.

* A36C0 uses D30FC for the three indexed vertices of each triangle. On
  the first triangle of a large, tightly packed draw, the render thread
  copies the camera, transform and vertex data. Eligibility requires
  64–512 eight-byte triangles, ten-byte source vertices and a range of
  48–256 vertex slots starting at zero. A worker publishes projections
  in groups of 16. D30FC checks live input bytes before using a result.
  Late, changed and unsupported inputs take the local path. Jobs drain
  before reusing their semaphore, buffer or thread. No guest pointer or
  GL context goes to the worker.
* Orthographic draws now use the D3438 clamp rules. At or behind the
  near plane, D3518 uses the saved reciprocal at matrix offset 156.
  D31C0 leaves screen XY intact, sets clip bit zero and returns the
  pre-OR mask byte in r1. The guest POP restores that reciprocal to r3.
  This branch has a different stack footprint and budget from D3218.
* Collision code reached through 29F8C and 20098 uses three- and
  four-component dot products. D1A7C and D1AC8 now preserve float order,
  flags, stack spills and the 24/32 instruction charges with native math.
  Set `BBV_DOT=0` to retain the generated functions.

Press L + R + SELECT after the camera settles on Skybean 2. Capture 600
frames and repeat on Touch 1. Collect the numbered CSV files from
`ux0:data/bounce/` and use `python3 vita/tools/analyze_vita_profile.py FILE`.
Compare median and P95 frame time, A36C0, 29F8C, worker waits and triangle
counts against 0.18. Check clipping when the camera moves through geometry
and during transitions. A win requires a repeatable on-device improvement.

* `mesh_sent` counts source slots queued. `mesh_uses` counts completed
  projections consumed on cache misses. A result can be reused and can
  cross a frame boundary. These counts differ from `job_vertices`, which
  measures later processing of GL vertex attributes.
* `ortho_calls` counts unclipped native orthographic projections and
  `dot_calls` counts both new vector reductions. `vertices_fallback`
  counts misses still requiring generated code.

Host checks use the commands in the 0.18 section. The worker test also
covers 600 projection batches, changing inputs, page splits, unavailable
pages and failed posts. In a headless replay, 360 scripted gameplay ticks
at each of 20 level starts matched 0.18 for guest budget, triangle count,
heap cursor and save data. In Skybean 2, between ticks 1 and 360, adding
the near-plane path reduced generated D30FC misses from 95,383 to 35
out of 341,181. This measures coverage on the host. It cannot predict
Vita frame rates or verify rendered pixels.

## 0.18 · Wave 1 · Scene updates and geometry

Build with `PROFILE=1 bash vita/build.sh` for the new counters. Leave
`BBV_AFFINITY_TEST` unset. In the 0.17 Skybean 2 test, pinning the main
thread to CPU0 eliminated migration but did not improve frame time.
The default mask is unchanged.

* 29F98 skips runs of D2914 callbacks after checking each live function
  pointer. Every skipped iteration consumes 17 guest budget units and
  one pump tick. Runs stop before a pump boundary, another target or the
  final iteration. The generated loop handles the remainder. A changed
  block signature disables batching. Set `BBV_SCENE=0` for scalar dispatch.
* D2D28 and D2D84 use native three-component subtraction and addition.
  Partial budgets, unusual mappings and stack overlap use generated code.
* An NRenderer call often contains only one triangle. After 36 vertices in
  the current GL batch, eligible triangles snapshot UV and lighting data
  into their existing vertex slots. A contiguous suffix of at least 96
  pending vertices can run on one worker during GL state setup. Two workers
  can share 192 or more. The render thread joins them before providing data
  to GL. The workers never retain guest addresses for geometry. Small or
  mixed runs and failed posts finish locally. Use `BBV_GEOMETRY_JOBS=0`
  to disable deferred conversion.
* The GPU projection path adds the signed depth offset to view depth
  before clamping. The CPU still decides pupil bias and guest visibility.
  Set `BBV_GPU_BIAS=0` for CPU addition. Verify pupils, cutout geometry,
  overlapping surfaces, HUD and the death overlay on device.

Record 600 frames after the camera settles on Skybean 2 in 60 FPS mode
with L + R + SELECT. Repeat while playing Touch 1. Compare the same
routes and clock settings. The analyzer reads old and new captures.

* `batched_calls` is part of `zero_calls`. `vector_calls` counts native
  vector shortcuts. `job_vertices` counts worker vertices within the
  fast textured path. Worker and wait timers include both job types.
* `scene_longest_us` is the largest single uninterrupted interval charged
  to the exclusive 29D5C timer. `scene_target` identifies a tagged
  direct call during that interval, or zero outside those calls. A gap
  can include preemption. The interval is already in the phase total.

Run host checks after generating portable C and building host objects.

```sh
python3 vita/tools/test_wave18.py
bash vita/tools/test_vita_math.sh
python3 vita/tools/test_vita_profile.py
bash vita/tools/bench_scene.sh
```

The scene benchmark compares the generated loop with identical zero-return
targets and synthetic input, checking the final guest context and pump count.
Whole-level host timings varied between runs. With GL disabled the new
CPU paths matched the previous guest budgets, triangle counts, heap cursor
and save bytes over 360 scripted gameplay ticks at 20 level starts. Real
Vita frame times and the FluxGL shader still need a hardware check.

## 0.17 · Wave 1 · CPU affinity experiment

The ordinary Profile and release builds keep the original scheduling policy.
For the optional test run

```sh
PROFILE=1 BBV_AFFINITY_TEST=1 bash vita/build.sh
```

Install the resulting `0.17-Affinity.vpk` from `build/vita/`. It uses the
same title ID. Wait for gameplay to settle in Skybean 2, select the 60 FPS
mode and hold a fixed view with no movement. Tap L + R + SELECT together
once. Keep the clock settings unchanged for all 600 frames. Transfer the
newest numbered CSV from `ux0:data/bounce/` and run

```sh
python3 vita/tools/analyze_vita_profile.py path/to/profile-0001.csv
```

The test starts only when the main thread can run on all three user cores.
A uses the original mask (0x70000). B pins the main thread to CPU0 (0x10000).
The two pixel workers stay on CPU1 and CPU2. The capture uses twelve 50-frame
blocks in the order AB BA BA AB AB BA. It restores the original mask on
completion, early stop and menu entry. If the SDK fails to restore the mask
twice, restart the application. The experiment never changes the CPU clock.

The CSV column `affinity_trial` contains 0 for normal profiling, 1 for A, 2
for B and -1 for an unsupported mask or a failed operation. The analyzer
checks actual masks and CPU IDs. It discards the first five frames in each
block. For the paired comparison it skips pairs if mean triangle count or
draw calls differ by over 5% (one count tolerance). A negative difference
means a shorter frame on CPU0. Inspect the frame time distribution and
repeat at another fixed view before deciding on a default. The per-core
idle estimates include other processes. Main thread time includes busy
waits. The sample at the end of a frame cannot tell how long the thread
spent on each core.

Run `python3 vita/tools/test_affinity.py` for host-side tests of the capture,
mask restoration and analyzer with simulated kernel counters.

## 0.16 · Wave 1 · Thread scheduling and CPU work

Start a Profile capture with L + R + SELECT after entering Touch 1
(D_bt01, skybean_level05.hgr). Keep the same FPS mode, clocks, display
settings and route. Release the buttons and let 600 frames complete.
Run `python3 vita/tools/analyze_vita_profile.py path/to/profile-NNNN.csv`
on the file from `ux0:data/bounce/`.

The main thread can run on several cores during one capture. The analyzer
reports core samples, affinity, migration and preemption counts from the
kernel. Samples at presentation are not a residency histogram. System idle
counters cover all software on each core. The analyzer estimates ratios from
counter deltas over consecutive frames, handling 32-bit wrap and excluding
pause gaps in 0.16. The time counters can update in bursts. Compare long
runs and check the raw counters if an API returns zero or an implausible
ratio. Time scheduled includes any busy waits. SDL delays can overlap pacing
and other measured phases. Swap duration is host wall time, not a GPU timer.
The build leaves clocks, affinity and priorities unchanged.

Three default changes can be disabled independently when building.

* `BBV_MATH=0` keeps the original generated float calls in five routines
  including 20098. The optimized path inlines 171 sites, preserving the
  guest budget, register publication and order of operations.
* `BBV_TRI=0` keeps the original A36C0 argument setup. The fast path
  checks the mesh, stack and index spans before reading the three indices.
  It falls back for page boundaries and overlap. Experimental vertex reuse
  takes precedence when enabled.
* `BBV_STREAM=0` keeps subimage updates on consecutive large RGBA frames.
  Redefining a full texture can avoid a copy of the previous data in FluxGL.
  Check fades and HUD and compare upload time and minimum free VRAM.

Use `BBV_MATH=0 BBV_TRI=0 BBV_STREAM=0 PROFILE=1 bash vita/build.sh` for
a control with the same instrumentation. For the default test build use
`PROFILE=1 bash vita/build.sh`. Both commands write the same Profile VPK name.

Run `python3 vita/tools/test_wave16.py` after generating portable C. On a host
with GL disabled the 0.16 CPU paths matched the 0.15 control in guest budget,
triangle counts, heap cursor and save bytes across 360 scripted ticks at
each of 20 level starts. Timing varied across runs. Check performance,
graphics and frame pacing on the device before drawing conclusions.

## 0.15 · Wave 1 · Geometry

The renderer still uses the 0.14 shaders and the selected output resolution.
The textured path now reads each 32-byte indirect vertex through one page
lookup, then writes view-space XYZ, UV and smooth light directly into the
existing GL stream. Clipped or split records, flat lighting, the eye texture
and unsupported modes keep the previous path. No draw order changes.

With BBV_REUSE=1, direct D30FC calls reuse a transformed vertex on tag hits.
The generator must emit SYNC_OUT on a hit. Some later calls only publish
registers modified since the previous call. Omitting the first spill caused
a reproducible host failure on Score 2 at frame 206. The fix matched the
0.14 instruction budgets, triangle counts and heap counters on 360 gameplay
frames for each of 20 level starts. These headless checks skip GL. They
do not establish on-device speed or full level completion.

Run `python3 vita/tools/test_wave1.py` after generating portable C to compare
shader inputs against the general path and check mask, spill and budget handling.
Use `python3 vita/tools/test_wave1.py --bench` for six alternating host trials
per lighting mode (1.2 million textured triangles per sample, CPU only).
The private compilation units are cached separately by profile and direct-import
mode in build/vita. Vertex reuse is experimental and off by default.
In four headless host runs the median of per-run thread-time medians
increased from 1.74 to 1.81 ms on Skybean 3 and from 3.53 to 3.59 ms
on Score 2. These are x86 host measurements with GL disabled. For an
on-device comparison use `BBV_REUSE=1 PROFILE=1 bash vita/build.sh`
and compare against the default Profile build with the same GPU path.

For hardware comparisons, build with `PROFILE=1 bash vita/build.sh`. Start a
capture with L + R + SELECT and release the buttons. Capture ends after 600
frames or on a second press. Compare the same route in Skybean 3 and Score 2
with 0.14 Profile at identical clock, camera and FPS settings. Review the
median and P95 frame times and inspect pupil depth, foreground overlays,
texture seams and near-plane clipping.

```sh
python3 vita/tools/analyze_vita_profile.py path/to/profile-0001.csv
```

Files are written to `ux0:data/bounce/profile-NNNN.csv`. The new
`vertex_reuses` counter measures direct-call hits and is zero by default. `fast_tris` is the subset
of `gpu_tris` using the single-pass emitter. Neither measures GPU duration.
