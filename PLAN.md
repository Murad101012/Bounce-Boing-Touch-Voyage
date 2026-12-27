# Port plan — *Bounce Boing Voyage* → native Linux, then Android

**Vita update, 2026-12-26** — [The N-Gage-only VPK and host tests](docs/vita.md)
cover 0.03 RU with FluxGL v1.2.0-beta-test and VRAM measurements. A clean run entered gameplay.
Skybean 2 remains unavailable. The map rejects its selection to avoid a
guest material loader failure. On-device tests of the update are pending.

**Status (2026-10-30): P0 approved; P1 pipeline spike passed. `GameMain` is
lifted to C, compiled natively and matches Unicorn at 11 import boundaries.
P2 boot-path lift is active: Thumb gap scanning raises static coverage to
85.8%, and `FUN_0004e910` matches Unicorn to its first HLE call. The previous
manual-decompilation plan is archived at
[`docs/plan/archive/manual-decomp-plan.md`](docs/plan/archive/manual-decomp-plan.md).**

This is the master index. The detailed plan lives in [`docs/plan/`](docs/plan/README.md).

## Goal

A faithful native build of the N-Gage 2.0 game on Linux first, then Android:
same gameplay, levels and feel, plus modern presentation and input. The dead
N-Gage online services, account/store upsell, licence check and leaderboards
are stripped.

## Strategy

Use the same class of technique as LAS Recomp and the BOTW Android port:
**static ARM32 recompilation plus HLE**, not a JIT and not a manual rewrite of
the decompiled corpus.

- The game's own ARM code is translated ahead of time into portable C and
  compiled by the host toolchain.
- The original data image stays in a 32-bit guest address space, so vtables,
  absolute pointers and the game's own loaders keep working.
- Symbian, N-Gage platform and S60 services are HLE'd behind the original
  import ordinals.
- The shipped renderer is recompiled; only its three `scppnwdl` pixel-layer
  calls need a host implementation. This is far smaller than rewriting N3D.
- The decompiled corpus remains valuable as a map: function boundaries, RTTI,
  vtables, imports, HLE semantics and crash history. It is no longer the
  runtime.

The detailed architecture and the reason for this choice are in
[`docs/plan/architecture.md`](docs/plan/architecture.md).

## Why this shape

- BOTW's repository starts from LAS Recomp Beta 3 and inherits its engine
  almost entirely; BOTW first booted on 2026-10-18 with that inherited engine.
- LAS has ~121,651 functions, but only ~28,684 execute and 12,862 cover
  99.999% of executed blocks. BOTW has 223,269 main functions and 14,849 SDK
  functions, yet the reused engine made it playable in days.
- The hard part is the recompilation runtime, HLE and graphics boundary, not
  the game's function count.
- This game is much smaller: ~2,700 functions across the modules worth
  recompiling, and the renderer talks to only three pixel-layer functions.
- LAS's lifter is AArch64-only and cannot be reused. The closest reusable
  reference is `3dsrecomp` (MIT): ARMv6K ARM/Thumb/VFP to C, with a
  context/host ABI, interpreter fallback and differential verification. The
  N-Gage 2.0 devices are ARM11/ARMv6-class, so the instruction set is a close
  match.

## Milestones

| # | Milestone | Gate |
| --- | --- | --- |
| P0 | Plan and folder restructure | this document set approved |
| P1 | E32 → lifter → C pipeline spike | **PASS** — [`p1-evidence.md`](docs/plan/p1-evidence.md) |
| P2 | Full boot-path lift | every reachable boot instruction has C or a known fallback |
| P3 | Runtime + HLE boot | **PASS** — loader reaches `FUN_0004e37c` manager `+0x9b = 1` (see [`p2-evidence.md`](docs/plan/p2-evidence.md)) |
| P4 | Renderer boundary | recompiled `NRenderer16` presents a frame through `scppnwdl` HLE |
| P5 | Playable vertical slice | title/splash → one playable level |
| P6 | Full game on Linux | all levels, cutscenes, saves, audio, input |
| P7 | Android | same runtime through SDL3/GLES, touch/gamepad |
| P8 | Modern features | upscaling, widescreen, AA, high-refresh presentation |

The phase-by-phase work list, acceptance criteria and time boxes are in
[`docs/plan/workflow.md`](docs/plan/workflow.md).

## Honest schedule

The first frame is a realistic **two-week spike target** if the `3dsrecomp`
adaptation works. A playable slice is likely **3–5 weeks**; a full Linux game
and Android port is **6–12+ weeks** depending on HLE and renderer surprises.
A finished modern port in one to two weeks is not realistic without falling
back to an existing emulator such as EKA2L1.

The schedule and fallback conditions are in
[`docs/plan/risks.md`](docs/plan/risks.md).

## Detailed plan

- [`docs/plan/README.md`](docs/plan/README.md) — index, status and glossary.
- [`docs/plan/architecture.md`](docs/plan/architecture.md) — module map, guest
  memory, CPU/ABI, dispatch, HLE and threading.
- [`docs/plan/lifter.md`](docs/plan/lifter.md) — E32 input, discovery, ARM/
  Thumb lifting, C emission and verification.
- [`docs/plan/graphics.md`](docs/plan/graphics.md) — `NRenderer16`,
  `scppnwdl`, framebuffer, upscaling and modern renderer path.
- [`docs/plan/workflow.md`](docs/plan/workflow.md) — phases, tasks, gates,
  commands and time boxes.
- [`docs/plan/tooling.md`](docs/plan/tooling.md) — researched tools, licences
  and what to reuse.
- [`docs/plan/layout.md`](docs/plan/layout.md) — proposed repository and build
  layout.
- [`docs/plan/risks.md`](docs/plan/risks.md) — risk register, decision gates
  and fallbacks.

## Current repository state

The manual path is paused. It produced a useful, working asset/SIS/E32/RTTI
pipeline and a compiling 2,057-function corpus, but it cannot reach the loader
milestone without continuing to repair decompiler conventions one function at
a time. Its current blockers (raw `SpriteSheet` vtable, `thunk_EXT_FUN_000000f8`
sleep ABI) are recorded in
[`docs/porting-playbook.md`](docs/porting-playbook.md) and
[`docs/port-organs.md`](docs/port-organs.md). They stay as fallback evidence,
not as the active work queue.

## Non-goals for the recompilation work

- Reimplementing the `.hgr`/`.ntx` loaders or the N3D renderer by hand.
- Renaming or beautifying the decompiled corpus.
- Online play, N-Gage account/store integration, achievements or DRM.
- Committing or distributing generated game code or game assets.
