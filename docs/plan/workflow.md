# Workflow

The plan is phased so that every step produces a runnable artifact and a
measurable gate. Do not start a phase until the previous gate has evidence.

## Time boxes

| Phase | Time box | Output |
| --- | --- | --- |
| P0 | 0.5 day | approved plan/layout |
| P1 | 1–2 days | one real function recompiled and verified |
| P2 | 2–4 days | complete boot-path lift + coverage report |
| P3 | 2–3 days | loader milestone, stable app loop |
| P4 | 2–3 days | first frame on Linux |
| P5 | 3–5 days | playable vertical slice |
| P6 | 2–4+ weeks | full Linux game |
| P7 | 1–3 weeks | Android |
| P8 | open | modern features/polish |

These are estimates for the critical path, assuming the `3dsrecomp` adaptation
works. They are not a promise. If P1 does not work in its time box, stop and
take a fallback decision (see `risks.md`).

## Parallel workstreams

Some work does not depend on the lifter and should proceed in parallel where
possible:

- **HLE inventory:** classify all 365 game imports, map ordinals to names,
  identify which are already covered by `src/organs`, and write ARM-ABI
  wrappers.
- **Graphics reverse:** recover the three `scppnwdl` signatures from
  `NRenderer16` call sites; build a stub that logs and presents.
- **Runtime skeleton:** page tables, guest memory, dispatch, context, host
  callbacks, logging and crash reports.
- **Build/Android:** SDL3 desktop build, NDK/Gradle scaffold, asset directory
  handling.
- **Verification:** interpreter oracle, per-instruction tests, boot trace
  comparison.

The critical path is: P1 → P2 → P3 → P4. HLE and graphics work can shorten P3
and P4 if prepared while the lifter is being adapted.

## P0 — Plan and layout

Tasks:

- archive the manual plan;
- write this plan set;
- update `README.md`/`AGENTS.md` links;
- decide the initial vendoring/fork strategy for `3dsrecomp`;
- get user approval before writing runtime code.

Gate: plan accepted, no code changes outside documentation.

## P1 — Pipeline spike

Goal: prove the donor lifter can produce runnable C for this binary.

Tasks:

1. Add an E32 frontend producing the normalized image JSON and code/data
   blobs. Reuse `tools/e32parse.py`; add a Rust reader or JSON handoff.
2. Add `GameMain` (`0x5a240`) and a few callees as seeds.
3. Adapt the `3dsrecomp` codegen to emit a C function with the `Context` ABI.
4. Write a minimal runtime harness:
   - allocate page tables;
   - map the code/data image;
   - implement `lookup` for the few lifted functions;
   - implement `interpret` as a stub that aborts with a trace;
   - provide HLE stubs for imports reached by the function.
5. Run the lifted function and compare with an interpreter (Zakuro or Unicorn)
   for at least one call/return and one memory access.

Deliverables:

- `build/recomp/game/code000.c` for the spike;
- `build/recomp/manifest.json`;
- `build/recomp/coverage.json`;
- a reproducible command in the plan.

Gate: the function runs from the harness and matches the oracle on registers,
flags and touched memory.

If the gate fails within two days, take the lifter fallback in `risks.md`.

## P2 — Boot-path lift

Goal: lift the full loader/app boot path, not the whole game yet.

Tasks:

1. Discover functions from E32 entry, direct calls, RTTI vtables, data
   pointers and Ghidra `INDEX.tsv`.
2. Lift all reachable functions from the loader entry `FUN_0004e910` and
   `FUN_0004e37c`.
3. Add remaining common instructions until the boot path has no unknown
   instruction; record fallback addresses.
4. Build the dispatch table and guest vtables/function pointers.
5. Add the interpreter fallback and the hint loop.
6. Verify a sample of functions per instruction family, then the loader path
   end-to-end against the interpreter.

Deliverables:

- `build/recomp/functions.tsv` with status for every discovered function;
- `build/recomp/coverage.json` with zero unexplained instructions on the boot
  path;
- generated C that compiles with no errors;
- a boot trace diff against the oracle.

Gate:

- all boot-path instructions are lifted or explicitly fallback-marked;
- generated C compiles;
- the boot trace reaches the same function sequence as the oracle up to the
  first HLE boundary.

## P3 — Runtime and HLE boot

Goal: run the real loader and reach the manager byte `+0x9b = 1`.

Tasks:

1. Implement guest memory: image, BSS, stack, heap, page tables, fault reports.
2. Implement thread HLE: create, start, exit, sleep, TLS.
3. Implement the imports needed by the loader path:
   - libc: memory, strings, file I/O, formatting;
   - libm: the soft-float/math ordinals the game uses;
   - euser: heap, thread, timing, descriptor basics;
   - libstdcpp: the seven ordinals;
   - efsrv / ngifilemanager: asset path mapping and file reads;
   - `runtime`/`ngiutil`/`ArenaEnv`: the math helpers.
4. Port the working semantics from `src/organs` into ARM-ABI HLE callbacks.
5. Add a deterministic scheduler and a 30 Hz guest clock.
6. Compare the loader log and manager state with the manual harness.

Known target facts:

- `FUN_0004e37c` sets manager `+0x9b = 1`; that is the loader milestone.
- The manual harness reached the loading screen assets and then crashed on the
  raw `SpriteSheet` vtable. The recompiled path should not have that exact
  relocation bug, but the same object-lifetime/HLE issues may surface.
- The original frame interval is 33,332 µs.

Deliverables:

- `build/boot-recomp` or equivalent;
- boot log with the same key events as the manual harness;
- `+0x9b = 1` observed;
- stable app loop for at least 60 seconds.

Gate: loader milestone reached and the app loop runs without a crash or
unexplained stall.

## P4 — First frame

Goal: present an actual frame through the recompiled renderer.

Tasks:

1. Recompile `NRenderer16_2000afc0.dll` (594 functions) and link it with the
   game.
2. HLE its four `drtaeabi` imports.
3. Reverse the three `scppnwdl` call sites and implement them enough to present
   the RGB565 back buffer.
4. Add an SDL3 window, texture, integer scaling and frame pacing.
5. Add frame hashing and screenshot capture.
6. Compare the first stable frame with EKA2L1 or a reference capture.

Deliverables:

- `build/ngage-recomp` Linux executable;
- screenshot at 176×208 and scaled;
- frame hash and log;
- no missing renderer imports.

Gate: a recognizable frame is presented, the app loop remains stable, and the
same frame can be reproduced from a clean run.

This is the realistic two-week target.

## P5 — Playable vertical slice

Goal: title/splash → one playable level, with input and audio.

Tasks:

1. Translate SDL keyboard/gamepad input into the game's N-Gage key state.
2. Implement the audio manager HLE and SDL3 audio output.
3. Finish asset loading through the original game loaders.
4. Stabilize scene transitions, timers and the 30 Hz loop.
5. Add save-file path mapping and the original save format.
6. Fix the first wave of lift/HLE bugs found by gameplay.

Gate: a user can start the game, enter one level, move, and exit cleanly.

## P6 — Full Linux game

Goal: all levels, cutscenes, world map, menus, saves, audio, stable
performance.

Tasks:

- close function coverage for every executed function;
- eliminate interpreter fallback on reachable paths;
- handle any VFP/coprocessor instructions;
- finish HLE for euser/file/audio/network-stripped paths;
- fix renderer edge cases, palette/texture formats, transparency;
- add crash reports, logging and watchpoints;
- package a Linux binary/AppImage or simple tarball.

Gate: complete playthrough without crashes, with a coverage report and a list
of known differences.

## P7 — Android

Goal: same runtime on Android with touch/gamepad and a playable frame rate.

Tasks:

- NDK build of the runtime and generated C;
- SDL3 Android activity;
- asset/data directory and save location;
- GLES/SDL presentation for 176×208;
- touch controls mapped to N-Gage keys;
- suspend/resume, audio focus, lifecycle;
- performance and thermal checks.

Gate: installable APK boots to gameplay on a real device.

## P8 — Modern features

Ordered by value and risk:

1. Integer/linear upscaling and fullscreen (already in P4).
2. Aspect modes (original, stretch, widescreen if the camera patch works).
3. Internal resolution scaling if the renderer supports it.
4. Post-process AA or higher-resolution rendering.
5. Display-rate presentation; 30 Hz simulation stays fixed.
6. Modern input remapping, audio mixing, save management.
7. Optional N3D HLE/modern renderer if the software renderer is the bottleneck.

Each feature is opt-in and must not change default gameplay fidelity.

## Commands (planned, not yet implemented)

These are the intended developer commands. They do not exist yet:

```sh
# metadata
make recomp-image          # E32 -> build/recomp/image.json + blobs

# lift + compile
make recomp                # generate C and build libgame
make recomp-verify         # differential tests against the oracle

# runtime
make runtime               # Linux SDL3 executable
make boot-recomp           # boot to the current blocker

# Android
make android               # Gradle/NDK build
```

The existing commands remain for the fallback/manual path:

```sh
make all                   # package -> SIS -> E32 -> RTTI -> decompile
make legacy                # decompiled-C scaffold
make boot                  # manual boot harness
```

## Definition of done for each phase

A phase is done only when:

- the deliverable exists in the repository or `build/`;
- the gate evidence is recorded (log, screenshot, coverage JSON, test output);
- the next session can reproduce it from the documented command;
- any new trap is written into the relevant doc before moving on.

## What to do when stuck

1. Reduce to the smallest lifted function or HLE call that reproduces the
   problem.
2. Compare against the interpreter from the same state.
3. Check whether the fault is a lift bug (wrong registers/flags/memory), an HLE
   bug (wrong arguments/return/object lifetime), or a host platform bug (input,
   timing, presentation).
4. Write the evidence into the plan or playbook before changing code.
5. If the critical path is blocked for more than a day, take a decision gate
   from `risks.md` rather than extending the phase silently.
