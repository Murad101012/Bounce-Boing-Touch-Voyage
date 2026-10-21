# Port plan — *Bounce Boing Voyage* (N-Gage 2.0) → native Linux, then Android

## Goal

A faithful, native build of the game: same gameplay, same levels, same feel —
plus modern conveniences (higher resolution, upscaling, widescreen) — running on
Linux first, Android later. The N-Gage online services (N-Gage account, store
upsell, online leaderboards, the licence/DRM check) are **stripped**: they no
longer exist as services, so reproducing them would be pointless.

---

## The key finding that shapes everything

The 2,057-function decompiled corpus is **not** a pile of unreadable assembly.
Ghidra's ARM decompiler emits ordinary C, and that C is ~85% compilable
*as-is* on a modern toolchain. The reasons it ports:

| Property | Consequence |
| --- | --- |
| Zero floating-point literals in the entire corpus | Every value is integer-typed, so the x86-64 SysV ABI and ARM AAPCS pass arguments identically (core registers, stack for overflow) |
| Ghidra types all FP as `undefined4`/`undefined8` | No float/double argument-register mismatch |
| Structure returns already appear as an explicit out-pointer | Same behaviour on both ABIs |
| The original is 32-bit ARM | Build the scaffold 32-bit (`-m32`) so pointers stay 32-bit |

So the port is **not** "hand-rewrite 1,500 functions from assembly". It is
"make a mechanical, compiler-driven scaffold, then replace the organs inside
it". The compiler and linker become the work-list generator.

---

## Where we are

| Stage | State |
| --- | --- |
| `.ngage` → MIME parts | done |
| SISX → game files | done (366 files) |
| E32 → ELF32 ARM (6 binaries) | done |
| RTTI → 99 classes / 592 methods | done (game only) |
| Decompilation | **done** — 3,422 functions across 6 binaries |
| Import naming | 163/365 exact; 202 ARM-runtime slots unresolved (harmless — see below) |
| **Compilable scaffold** | **1,982 / 2,057 files compile** (`make legacy`), 77 errors left, all singletons |
| Asset formats (`.hgr` / `.ntx` / `.rsc`) | not started |
| Engine interface map | not started |
| Organ replacement | not started |

### The scaffold, concretely

`tools/mklegacy.py` turns the corpus into a compilable C project:

* placeholder types → real C types (`undefined4` → `uint32_t`, `code` → a
  pointer-returning function pointer, …);
* one prototype per function, taken from the definitions themselves so
  declarations and definitions cannot disagree;
* every `void` function becomes `void *`, so both value uses and statement
  uses compile;
* global data typed from the Ghidra symbol table, with `DAT_` names resolved
  by address and refined by how the corpus actually uses them (pointer vs byte
  flag vs word);
* the ARM/ACLE inline-assembly pseudo functions (`CONCAT22`, `SBORROW4`,
  `CARRY4`, …) — 480 call sites — declared and stubbed in `pseudo_ops.c`;
* Symbian P.I.P.S macros (`SLOAD*`/`SSTORE*`) provided.

Remaining errors are 554, in five small classes: Ghidra struct-field
synthetics (`->_2_2_`), cross-function `LAB_` references, a few undeclared
symbols, and pointer/integer operand mismatches. Each is a one-line fix.

---

## Strategy: three tracks, in this order

### Track A — finish the compiling scaffold (mechanical)

Finish the 326 remaining files, then **link** it. The linker's undefined
symbols are the precise list of everything the game needs from the outside
world. That list *is* the port surface.

Exit criterion: a 32-bit Linux binary that links against stub organs.

### Track B — types and classes (demoted: no beautification pass)

**Decision: no naming or beautification pass.** The goal is a working port,
not a pretty listing. The decompiled code keeps Ghidra's names
(`param_1`, `iVar2`, `DAT_00400134`) and the 592 RTTI-derived names we
already recovered for free (`CBounceApp::vfunc_3`). Renaming `var27` to
`playerHealth` is explicitly out of scope.

What is *not* dropped, because it is required to swap the engine:

* the **vtable map** — 171 recovered vtables and their slot layout, which
  defines the engine interfaces the port must provide;
* the **class list** — 99 classes, used to organise the port into files;
* **function-level names where they carry information** (the engine's 52
  interface methods, the asset loaders, the organs).

Where the port code is *new* — the renderer, the loaders, the shims — it gets
real, readable names, because that code is written by hand.

### Track C — replace the organs

The corrected architecture of what the game actually is:

```
Bounce3D.exe                 the game: logic, scenes, actions, camera   <- PORT
  |-- renderer abstraction    the game's own interface to a renderer    <- KEEP
  |     `-- NRenderer16_2000afc0.dll   (in the package, 594 fns)      <- REPLACE
  |           `-- libGLES_CM  =  OpenGL ES 1.0                         <- REPLACE
  |-- ArenaEnv.dll            the ONLINE client (accounts/chat/rank)   <- STRIP
  |-- runtime.dll             N-Gage runtime, frame loop               <- PARTIAL
  |-- ngiutil.dll             N-Gage utilities: audio, file I/O        <- REPLACE
  `-- assets: .hgr .ntx .wav  scenes, textures, sounds                <- PARSE
```

The Arena SDK documentation settled a long-standing ambiguity: **N-Gage
"Arena" is the online multiplayer platform** (Nokia's purchase of Sega's
SNAP technology), not a 3D engine. `ArenaEnv.dll` is therefore the online
client - the subsystem the port strips. The game corroborates it with its
own `ArenaObserver` class (8 virtual slots) taking the Arena observer
interface.

That is good news for scope: the expensive part of the port is the
*renderer* and the *game logic*, and the renderer's specification is now
complete (see below).

In risk order. Each organ is a layer; the game logic above it does not change.

**The N-Gage SDK resolved the hardest unknown.** `NRenderer.h` +
`NRenderer.lib` (SDK 6.1) specify the renderer class the game ships as
`NRenderer16_2000afc0.dll`: its member layout, its render-state/depth/mix
enums with exact values, and its 242 exported draw and state methods. The
layer under it is plain **OpenGL ES 1.0** (`libGLES_CM`), so the graphics
organ is a fixed-function software rasteriser over GLES 1.0 — and GLES 3.0
is a direct mapping of its state table. See `docs/formats/nrenderer.md`.

| Organ | Where it lives | Replacement | Risk |
| --- | --- | --- | --- |
| ARM C++ runtime (259 imports) | `drtaeabi`/`dfpaeabi`/`drtrvct2_2` | **nothing** — a modern toolchain provides it | none |
| Symbian OS (94 calls) | `libc`/`libm`/`libpthread`/`libstdcpp`/`libz`/`euser` | POSIX + libc++ behind a thin shim | low |
| N-Gage file I/O (783 KB DLL) | `ngifilemanagerfactory_2000afc0.dll` | `std::filesystem`; keep the `GameSaves`/`as.dat` formats so old saves load | low |
| N-Gage audio | `ngiutil` + the game's own `AudioManagerNGI` | miniaudio or SDL2 audio behind `IAudioManager` | low |
| Keypad input | the game's own `KeyConfigurator` | SDL2/GLFW events; keep the N-Gage control scheme, add optional modern extras | low |
| N-Gage 3D engine | `ArenaEnv.dll` + `NRenderer16_2000afc0.dll` (558 KB) | **OpenGL** | medium-high |
| Assets | `.hgr` (30), `.ntx` (222), `.rsc`, `config.xml` | loaders for the original formats | medium |
| DRM / licence | `BounceBVCrack.dll` | not reimplemented (deliberate) | none |
| Online | N-Gage account, upsell, leaderboards | stripped (deliberate) | none |

The engine is the only hard organ. Two routes:

* **Route A — reimplement the N3D API on OpenGL.** The game's engine-facing
  code stays untouched; the recovered interfaces get OpenGL implementations.
  Mechanical, but you inherit N3D's fixed-function pipeline (lighting, fog,
  alpha, sprite/particle layers), which modern GPUs have no direct equivalent
  for — it has to be rebuilt with shaders.
* **Route B — write a new renderer for the game's own scene format.** Skip the
  N3D abstraction: parse `.hgr`/`.ntx` into modern meshes and textures, and
  drive the view from the game's own camera and physics logic.
  Cleaner result, sidesteps reproducing N3D quirks.

**Recommendation: Route B**, using Route A's interface map to learn what the
renderer was doing. The interface map is the key artefact either way.

### The asset layer, in detail

| Format | Count | What it is | Work |
| --- | --- | --- | --- |
| `.ntx` | 222 | N3D **textures** (pixel data) | reverse the format from `NRenderer16` |
| `.hgr` | 30 | **scene files** — magic `hgrf`, versioned, float vertex data, texture references by authoring name (`perfect_star.tga` ships as `perfect_star.ntx`) | the parser is in the *game's* own decompiled code |
| `.wav` | 84 | **standard RIFF/WAVE PCM**, 8 kHz mono 8-bit | **none** |
| `.png` | 9 | standard PNG | **none** |
| `.rsc`, `.dat`, `.prs`, `.bin` | 10 | Symbian resources / opaque | small |

Two loaders, written once, used twice:

* at runtime, by the game;
* offline, by a small exporter that writes models to glTF/OBJ so the assets
  can be opened and inspected in Blender. That is a *comprehension* tool, not
  a build step — the shipped game loads the original files directly, so the
  port plays the original levels with the original layout and no asset
  authoring.

Whether geometry lives wholly in `.hgr` or partly in `.ntx` is still open; it
decides whether the data layer is ~300 or ~3,000 lines. Half a day on the
file headers settles it.

---

## Modern features (the part the original could not do)

**The one rule that makes all of this safe:** the *simulation* keeps the
original's fixed tick rate, and only the *renderer* runs at display rate.

The original ran at a fixed rate (N-Gage QD, ~30 fps) and its logic is
per-frame, not per-second. Driving the logic per rendered frame would make a
120 Hz display run the game 4× too fast. So:

```
fixed 30 Hz simulation  ──►  interpolated state  ──►  render at display rate
```

That gives **high FPS** (smooth rendering at 60/120/144 Hz) with **identical
gameplay** (physics, scoring and timers tick exactly as the original).

* **Internal render resolution.** The scene renders into an offscreen
  target at a selectable resolution — the original 176×208, or 2×/3×/4× of
  it, or a resolution matching the window. Textures and sprites are filtered
  accordingly, so the pixel-art look is preserved at 1× and smooth at high
  resolution.
* **Upscaling.** Two modes: *integer* (nearest, pixel-exact — the original
  look on a modern display) and *filtered* (linear, smooth). Toggleable at
  runtime.
* **Aspect modes.** *Original* (letterboxed, 176×208 aspect), *Widescreen*
  (vertical FOV preserved, more horizontal view — no stretching), and
  *Stretch* (fill, distorted) for people who want it.
* **Fullscreen, vsync toggle, high-DPI, configurable MSAA, resolution list.**
* **Modern input** alongside the N-Gage keypad (gamepad, keyboard), with
  the original scheme preserved as the default.
* **Modern audio** (positional mixing, separate music/SFX volume) behind the
  same `IAudioManager` interface the game already uses.
* **Save files** in the platform's save directory, with the original
  `GameSaves`/`as.dat` format preserved so existing saves still load.

---

## Milestones

| # | Milestone | Unblocks |
| --- | --- | --- |
| M1 | Scaffold links against stub organs | the real link surface |
| M2 | `.hgr` / `.ntx` loaders reading real data | anything visible |
| M3 | Engine interface map (`docs/interfaces.md`) | the renderer swap |
| M4 | Classes promoted to real C++ (Track B) | maintainable logic |
| M5 | Vertical slice: title screen → one playable level | feedback on effort |
| M6 | All organs swapped; all levels, cutscenes, world map | the port |
| M7 | Linux packaging → Android packaging | distribution |

---

## Fidelity reference

`docs/platform-fidelity.md` collects the facts that decide "identical":
176x208 RGB565 native framebuffer (with the N-Gage's 0-240 channel range),
16.16 fixed-point 3D maths, the fixed-tick simulation rule, and the
renderer spec. The remaining unknowns are all derivable from binaries
already in hand.

## Honest expectations

* **Scale.** ~1,500 meaningful functions to turn into readable C++ and
  a renderer to write. This is weeks of work. The scaffold exists so that
  work is mechanical rather than archaeological.
* **Fidelity.** The gameplay can match closely — it is deterministic logic
  over fixed data. The *look* depends on N3D's fixed-function pipeline, and
  Route B will look modern rather than identical.
* **Names.** 202 ARM-runtime imports stay unnamed. They cost nothing: a
  modern toolchain supplies that runtime, so those calls disappear entirely
  once the code is recompiled.
* **Reference footage.** Decompiled code tells you what the code does, not
  what the game looks like. A QD ROM + EKA2L1 would give that. It is
  optional, but genuinely useful for checking the port's behaviour.

---

## Commands

```bash
make check        # toolchain
make all          # extract -> sis -> elf -> rtti -> decompile
make legacy       # compilable C scaffold (32-bit) + error count
make decompile    # decompile every binary
ls build/decompiled/*/INDEX.tsv
```

Layout: `game.n-gage` (input), `tools/` (parsers + scaffold generator),
`ghidra-scripts/`, `vendor/ghidra_12.1.4_PUBLIC/` (backend), `build/`
(generated), `src/legacy/` (the scaffold).
