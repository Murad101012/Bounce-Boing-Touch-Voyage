# Static recompilation plan

This folder is the durable plan for the native port. `PLAN.md` at the
repository root is the short entry point; this file is the index and status
ledger.

## Decision

**Chosen path: static ARM32 recompilation plus HLE**, in the style of LAS Recomp
and the BOTW Android port.

The original game's ARM instructions are translated to C ahead of time,
compiled by the host toolchain, and linked with a runtime that supplies the
Symbian/N-Gage platform and presents graphics. The original data image remains
in a 32-bit guest address space so absolute pointers, vtables and the game's
own asset loaders continue to work.

**Rejected as the primary path:** continuing the manual repair of Ghidra's
decompiled C. It is still useful as a map and as fallback evidence, but it is
not the runtime.

**Not chosen:** EKA2L1 with Dynarmic as the shipped runtime. It is emulation,
not a native recompilation. It remains useful as a behavioural oracle, a
screenshot reference, and an emergency playable baseline.

## Document map

| File | Contents |
| --- | --- |
| [`architecture.md`](architecture.md) | Module map, guest memory, CPU/ABI, dispatch, HLE, threads, platform layers |
| [`lifter.md`](lifter.md) | E32 frontend, function discovery, ARM/Thumb lifting, C emission, verification |
| [`graphics.md`](graphics.md) | `NRenderer16`, `scppnwdl`, framebuffer, upscaling, modern renderer path |
| [`workflow.md`](workflow.md) | Phases, tasks, acceptance gates, commands and time boxes |
| [`tooling.md`](tooling.md) | Tools researched, licences, what to reuse and what not to |
| [`layout.md`](layout.md) | Proposed source/build/repository layout |
| [`risks.md`](risks.md) | Risk register, decision gates and fallbacks |
| [`p1-evidence.md`](p1-evidence.md) | P1 gate evidence, commands and caveats |
| [`p2-evidence.md`](p2-evidence.md) | P2 progress: Thumb scanning, coverage and boot trace |
| [`archive/manual-decomp-plan.md`](archive/manual-decomp-plan.md) | The superseded manual plan, kept for history |

## Status ledger

Update this table when a phase starts or a gate changes. Do not mark a phase
done until its gate evidence exists in the repository.

| Phase | State | Evidence |
| --- | --- | --- |
| P0 — plan and layout | **complete** | this folder; approved 2026-10-30 |
| P1 — pipeline spike | **complete** | [`p1-evidence.md`](p1-evidence.md) |
| P2 — boot-path lift | **active** | [`p2-evidence.md`](p2-evidence.md); 85.8% coverage, `0x4e910` matches to first HLE |
| P3 — runtime/HLE boot | pending | — |
| P4 — first frame | pending | — |
| P5 — playable slice | pending | — |
| P6 — full Linux game | pending | — |
| P7 — Android | pending | — |
| P8 — modern features | pending | — |

## Current facts that shape the plan

- The game binary is `Bounce3D.exe`: 985,692 bytes, 2,057 functions, code at
  `0x8000`, data at `0x400000`, entry point `0x0` (the real startup path is
  reached through the loader).
- The shipped renderer `NRenderer16_2000afc0.dll` is a software rasterizer.
  It imports only four `drtaeabi` functions and three `scppnwdl` functions.
  The graphics HLE boundary is therefore tiny; the N3D implementation is
  inside the recompiled renderer, not behind an imported GLES API.
- `ngifilemanagerfactory_2000afc0.dll` imports 122 functions from libc,
  libpthread, euser, efsrv, `scppnwdl`, and the ARM runtime. HLE the file
  manager rather than recompile it in the first pass.
- `BBVdl.dll` is a 35-function game helper; recompile it.
- `BounceBVCrack.dll` is DRM; do not recompile or emulate it.
- The N-Gage 2.0 target is ARMv6-class. `3dsrecomp` targets ARMv6K and already
  emits ARM/Thumb/VFP C with a host-facing context ABI. Treat it as the
  primary donor/reference.
- The manual path already recovered RTTI (99 classes, 592 methods), 171
  vtables, import ordinals, asset formats and the loader flow. These are
  inputs to the recompiler, not wasted work.
- Raw RTTI/Ghidra addresses cannot be seeded blindly: many point at Thumb
  functions but carry no mode bit. Treating them as ARM produced ~25k false
  `svc` sites instead of 8. A seed needs a validated ARM/Thumb mode.

## Reading order for a new session

1. `AGENTS.md` — working rules and where things are.
2. `PLAN.md` — current strategy and milestones.
3. This file — status and document map.
4. `docs/plan/architecture.md` and `docs/plan/workflow.md`.
5. `docs/port-surface.md`, `docs/formats/nrenderer.md`,
   `docs/formats/n-gage2-platform.md` — the recovered facts.
6. `docs/porting-playbook.md` — legacy manual path, paused; useful for traps
   and crash history.

## Glossary

- **Guest** — the original 32-bit ARM program and its address space.
- **Lifter** — the ahead-of-time translator from ARM/Thumb machine code to C.
- **Runtime** — the C code that owns guest memory, CPU contexts, dispatch,
  threads, HLE and presentation.
- **HLE** — high-level emulation: implementing an imported platform function
  in host code instead of executing the original system library.
- **Dispatch** — the mapping from a guest code address to a compiled C
  function, including indirect branches and function-pointer tables.
- **Oracle** — a separate interpreter used during development to compare
  registers, flags and memory against the lifted code.
- **`scppnwdl`** — the S60v3 pixel layer imported by the renderer; only three
  ordinals are used by this game.
- **N3D** — Nokia's 3D renderer layer, implemented inside `NRenderer16`.

## Rules for this plan

- Record observed machine behaviour, not guesses. Cite an address, log,
  screenshot or command.
- Keep the plan and the code linked: every phase gate names the artefact that
  proves it.
- Generated game code and game assets never enter git.
- Update `PLAN.md` only when the strategy, phase or gate changes. Put detail
  here, not in the root file.
- The legacy manual path is not deleted. Reference it for recovered facts, but
  do not resume per-function repair unless a risk gate explicitly falls back to
  it.
