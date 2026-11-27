# Port plan — *Bounce Boing Voyage* (N-Gage 2.0) → native Linux, then Android

> **Archived 2026-10-30.** This plan is superseded by the
> [static-recompilation plan](../README.md) and the master
> [`PLAN.md`](../../../PLAN.md). It is kept because it contains the recovered
> formats, API facts, manual-port history and fallback evidence. Do not resume
> its per-function repair as the main strategy.

## Working rules

The rules for working on this project - what the user has decided, how
to commit, and the errors the decompiler makes - are in
[AGENTS.md](../../../AGENTS.md).  Read it first.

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
| **Compilable scaffold** | **2,055 / 2,057 objects compile**; the two remaining errors are the known `libm_ord148` duplicate-symbol conflicts |
| **Link** | done (`make legacy-link`) - one unresolved symbol, the stack protector helper |
| **Port surface** | done - 365 imported functions in 13 DLLs, 17 loader data symbols ([docs/port-surface.md](../../port-surface.md)) |
| Asset formats (`.hgr` / `.ntx` / `.rsc`) | `.hgr` header + texture names done, scene body pending |
| Engine interface map | **done** — 99 classes, 171 vtables, the frame loop and the platform API |
| Port skeleton | **done** — `make port` builds an SDL2 window with the 176×208 RGB565 framebuffer |
| Vtables and globals | **done** — 132 vtables and 312 globals rebuilt for the port (`tools/mkglobals.py`) |
| Plugin subsystem | **working** — the game's own loader, wrapper and opener reach the port's file system; the wide path is converted, the size/open work, and a read returns `hgrf` |
| Organ replacement | bootstrap in progress — the file system works and the loader reaches splash textures; the animation-property vector path is the current blocker. The OS layer (`SysNGI`) has not been started |
| Corpus defect, class 1 | **the lost first argument.**  A function that initialises the object in `r0` and returns `r0` unchanged loses its parameter in the decompilation, because the decompiler cannot see that `r0` survives the call.  ~80 call sites of `FUN_00064d78` are affected.  The first one (in the file opener) is fixed; the rest need the same treatment, propagated up the call chain |
| Next organ | the OS layer (`SysNGI`/`CRuntime`), then the C++ standard library - the game uses Symbian's STLport through seven `libstdcpp` ordinals |
| C library | **done** - the fifteen libc ordinals identified from their use and provided by the organ, including the sixteen unresolved thunks |
| Corpus defect, class 2 | **the lost pointer type.**  A `DAT_` the corpus uses as a pointer was declared as a word, so scalar C addition scaled by the pointee.  `DAT_00400234` is the string pool and needs *byte* offsets; `tools/mkglobals.py` now has a `BYTE_POINTERS` set for such names |
| Corpus defect, class 3 | the same lost-argument shape, one level down: the string pool's own constructor is called without its object, so the repair has to be propagated up the call chain rather than applied one call site at a time |
| Corpus defect, class 4 | **the miscast function pointer.**  `typedef void *(*code)()` made `(**(code **)slot)()` a double dereference; it must be a function type, `typedef void *code()` |
| Corpus defect, class 5 | **the rewritten string loop.**  Ghidra turns the walk over a path into `local[0] = *pc`, which empties the string; `tools/mklegacy.py` restores the advancing-pointer test |
| Corpus defect, class 6 | **the code-blob address.**  A code-section `DAT_` is already a pointer into the copied text; `&DAT_x` made it point at the pointer variable.  The generator now drops the `&` for those names |
| SDK constructors | **done** - the two SDK constructors now hand the object out, and all 121 call sites read the result |

### The scaffold, concretely

`tools/mklegacy.py` turns the corpus into a compilable C project:

* placeholder types → real C types (`undefined4` → `uint32_t`, `code` → a
  pointer-returning function *type*, …);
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

The generator now builds all 2,057 objects with zero errors.  The remaining
work is no longer compile errors; it is the defect classes above and the
missing organs.

---

## Strategy: three tracks, in this order

### Track A — the compiling scaffold (done)

All 2,057 files compile and the corpus links. The linker's undefined
symbols, together with the game's E32 import table, are the precise list
of everything the game needs from the outside world. That list *is* the
port surface, and it is in [docs/port-surface.md](../../port-surface.md).

What made it compile:

* the import table's per-DLL ordinal lists, so each import stub gets a
  name;
* one unprototyped declaration per function, because Ghidra's inferred
  arities disagree with its own call sites (an exact prototype would
  reject thousands of calls);
* C's rule that an unprototyped declaration's parameters must be
  promotable, so the handful of `char`/`short` parameters are widened to
  `int` in the definitions;
* a `*DAT_` rule that tells a dereference from a multiplication;
* the three recursive calls Ghidra dropped an argument from.

Exit criterion: met.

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

**The key realisation (2026-10-22): the game already contains the code
that reads its own formats.**  The `.hgr` scene loader (`FUN_0008cbac`),
the resource system (`Resources`, 43 methods) and the 3D context
(`N3D_Context`) are all in the decompiled corpus, and the corpus now
compiles in full.  The port therefore does **not** re-implement the file
formats, the resource graph or the scene graph - it replaces the few
things that touch the outside world:

| organ | what it is | what replaces it |
| --- | --- | --- |
| the file reader | 32 vtable slots, ~6 distinct methods (read u8, u16/u32 big endian, u32 raw, read N bytes) | a file over the port's asset directory |
| the renderer back end | `NRenderer16_2000afc0.dll`, `dlopen`ed at runtime, then `scppnwdl` | direct RGB565 into the framebuffer |
| the OS layer | `SysNGI` - the Symbian window, key events, files, sound | the SDL2 host |
| the platform maths | the nine `runtime`/`ngiutil`/`ArenaEnv` functions | `src/nga/` (done) |
| the file system | the game's `\\private\\2000AFC0\\data\\` paths | the port's asset directory |

The corrected architecture of what the game actually is:

```
Bounce3D.exe                 the game: logic, scenes, actions, camera   <- PORT
  |-- N3D_Context            the game's own 3D renderer context      <- PORT
  |     `-- NRenderer16_2000afc0.dll   (in the package, 594 fns)      <- REPLACE
  |           `-- scppnwdl.dll =  the S60v3 pixel layer               <- REPLACE
  |-- runtime.dll             N-Gage runtime: 4 float maths helpers  <- REPLACE
  |                              plus float-to-int conversions (no timer)
  |-- ngiutil.dll             N-Gage utilities: 3 more float helpers  <- REPLACE
  |-- ArenaEnv.dll            2 more float helpers (same maths)       <- REPLACE
  `-- assets: .hgr .ntx .wav  scenes, textures, sounds                <- PARSE
```

**Correction (2026-10-22).** The Arena SDK documentation settled a
long-standing ambiguity: **N-Gage "Arena" is the online multiplayer
platform** (Nokia's purchase of Sega's SNAP technology), not a 3D engine.
The game corroborates it with its own `ArenaObserver` class taking the
Arena observer interface.

But the *DLL* the game imports as `ArenaEnv` is **not** the online client.
The game links exactly nine functions from the three N-Gage platform DLLs,
and every one of them is a float operation or a float-to-integer conversion:

| symbol | what it is |
| --- | --- |
| `runtime#9` | double formatting helper |
| `runtime#10` | float → int32 conversion (not a timer) |
| `runtime#11` | float → int16 |
| `runtime#12` | float add |
| `ngiutil#13` | float divide |
| `ngiutil#14` | float multiply |
| `ngiutil#17` | float divide |
| `ArenaEnv#1` | platform bootstrap |
| `ArenaEnv#2` | float multiply |

> **Corrected 2026-10-28.** `runtime#10` is float-to-int32, not a timer;
> the old reading came from decompiled calls that discarded the argument.
> `ngiutil#13` is divide, not subtract.  See
> [docs/porting-playbook.md](../../porting-playbook.md).

The online client lives in the `NAF*` / `ngi*` libraries of the N-Gage 2.0
client package, which **the game never links**.  Stripping the online
features therefore costs the game nothing: the Arena code in the game is
the `ArenaObserver` class and the reachability/achievement bookkeeping, and
it is plain game logic, not a DLL dependency.  See
[docs/formats/n-gage2-platform.md](../../formats/n-gage2-platform.md).

### The runtime structure, decoded

The frame loop is fully recovered, which is what the port has to reproduce:

```
GameMain()                       0x5a240   logs "GameMain() entered"
  SysNGI::create                 0x5a3a4   the OS abstraction
  SysNGI::init                   0x5a850
  N3D_Context::create            0x7b7cc   the renderer
  Application::create            0x1b808   -> BounceApp
  loop {
      Application::running       0x5c030   a flag byte at app+0x266
      SysNGI::update             0x5b120   input, key state array (82 slots)
      wait until 33332 us elapsed   (libm#148 is a 64 bit microsecond clock)
      BounceApp::vfunc_2         0x1ac98   (app, dt_seconds, n3d, 3)
          accumulate dt          -> app+0x3cc
          dt - last              -> app+0x3c8
          clamp dt to 0.2f       -> app+0x3c4
          AudioManager::update
          GameScene::update      0x3373c   iterates the scene's item list
          GameScene::draw        0x33950   N3D::beginFrame, then each item's draw
  }
```

The original therefore runs at **30 Hz** (33332 µs) and drives the game with
a *variable* delta, clamped to 0.2 s.  The port keeps the simulation on a
fixed 30 Hz tick and the renderer at display rate, so the game does not
speed up on a fast monitor.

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
