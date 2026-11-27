# Risks, gates and fallbacks

## Risk register

Severity is for the static-recompilation path. “Cut” means it can stop the
schedule until resolved.

| # | Risk | Likelihood | Impact | Mitigation / gate |
| --- | --- | --- | --- | --- |
| R1 | `3dsrecomp` codegen cannot be separated from 3DS assumptions | medium | high | P1 two-day spike; adapter seam; fallback below |
| R2 | N-Gage code uses ARMv6 features the donor does not cover | low–medium | high | opcode coverage report; interpreter fallback; add VFP/coprocessor cases |
| R3 | E32 function discovery misses code reached only by data/table calls | medium | high | RTTI/data/vtable seeds; Ghidra map; interpreter hints; boot trace |
| R4 | Decompiler-derived function boundaries are wrong or merged | high | medium | treat addresses as seeds, not truth; decode/control-flow analysis; RTTI slot targets |
| R5 | HLE semantics are wrong (libc, euser, descriptors, libstdcpp) | high | high | reuse `src/organs`; EKA2L1 reference; small focused tests; log every call |
| R6 | Guest threading/timing differs from Symbian | medium | high | start cooperative; host threads/TLS; deterministic scheduler; 30 Hz clock |
| R7 | `scppnwdl` HLE is more than a blit | medium | high | reverse all call sites; model object lifetime; screenshot gate |
| R8 | Renderer needs objects allocated by a system module | medium | high | HLE consistent object layouts; or recompile that module too |
| R9 | First frame is reachable but looks wrong (format/stride/clip) | high | medium | frame hash + screenshot; compare EKA2L1; log scppnwdl args |
| R10 | 1–2 week expectation is not met | high | high | define two-week target as first frame, not full game; explicit gates; EKA2L1 fallback |
| R11 | Android lifecycle/audio/input issues | medium | medium | defer to P7; SDL3 patterns from LAS/BOTW |
| R12 | Generated C is too large/slow to compile | low | medium | shard 100–200 functions/file; parallel compile; `-O2` release only |
| R13 | Guest code is self-modifying or copied at runtime | low | high | write-to-code detection; interpreter fallback with hints; not expected for this game |
| R14 | Licence contamination (GPL code copied into runtime) | medium | high | EKA2L1/Unicorn dev-only; retain MIT/Apache notices; legal check before merge |
| R15 | Manual path evidence is lost or contradicted | medium | medium | archive plan; keep playbook marked “legacy”; record new facts in plan/format docs |

## Critical assumptions to test early

1. **ISA:** the game is ARMv6-class, not a variant with instructions outside
   the donor's coverage. Test by running the decoder over the whole text
   section and reporting unknown encodings.
2. **E32 image:** code/data can be loaded at their original guest addresses via
   page tables, and relative/absolute pointers need no relocation except
   imports.
3. **Dispatch:** vtables and function-pointer tables work without relocation
   because guest addresses are the keys.
4. **HLE:** the loader path's imports are a small enough set to implement
   before first frame.
5. **Graphics:** the three `scppnwdl` calls are a present/blit boundary, not a
   hidden rendering API.
6. **Threads:** the loader + app can be run cooperatively for the first
   milestones.

Each assumption has a cheap test. Run them before committing to long work.

## Decision gates

### G0 — plan approval (now)

- Plan set reviewed.
- Folder restructure accepted.
- No implementation until approval.

### G1 — donor spike (P1, 2 days)

Pass criteria:

- one real function is lifted by the adapted donor;
- it compiles and runs in a host harness;
- a call/return and a memory access match an interpreter.

If fail:

- switch to the minimal-lifter fallback; or
- evaluate EKA2L1 as a playable baseline while continuing.

### G2 — boot-path coverage (P2, day 5)

Pass criteria:

- every discovered boot-path instruction is lifted or explicitly marked;
- generated C compiles;
- boot trace matches the oracle to the first HLE boundary.

If fail:

- narrow to the loader path and use the interpreter to close gaps;
- if still blocked, fall back to the manual harness for the loader milestone
  while investigating the lifter.

### G3 — loader milestone (P3, day 8)

Pass criteria:

- `FUN_0004e37c` sets manager `+0x9b = 1`;
- app loop runs 60 seconds without crash;
- HLE call log matches expected loader events.

If fail:

- classify the fault (lift/HLE/platform) and reduce to a single function;
- if HLE semantics are the wall, use EKA2L1 to observe the original behavior.

### G4 — first frame (P4, day 10–12)

Pass criteria:

- recognizable frame presented;
- stable loop;
- frame hash reproducible;
- no missing renderer imports.

If fail:

- if renderer lift is wrong, verify renderer functions against the oracle;
- if `scppnwdl` is wrong, dump arguments and compare with a reference;
- if the renderer needs system objects, expand HLE or recompile the module.

### G5 — playable slice (P5, week 3–5)

Pass criteria:

- title/splash → one level;
- input and audio work;
- save path works or is explicitly deferred.

If fail: reassess scope and whether a modern renderer or EKA2L1 baseline is
needed.

## Fallbacks

### Fallback A — minimal ARM lifter

If the donor adaptation fails, write only the instruction subset the game
executes, using the same `Context`/`Host` ABI. Use:

- GBA-Recomp (Apache-2.0) for IR/emitter structure;
- N64Recomp (MIT) for dispatch/overlay ideas;
- 3dsrecomp (MIT) for instruction semantics and verification patterns.

This is slower than adapting the donor but still avoids a manual C rewrite.

### Fallback B — EKA2L1 playable baseline

If a playable build is needed before the static path is ready, package EKA2L1
with the game data and use it as a temporary baseline. This is **emulation**,
not the target architecture. It gives:

- reference screenshots and behavior;
- a way to test assets/saves;
- a user-facing stopgap.

Keep it separate from the static port. Do not copy GPLv3 code into the static
runtime.

### Fallback C — manual path for one milestone

Resume the manual harness only to reach a specific evidence point (e.g. loader
`+0x9b=1`) if it is faster than a lifter fix. Do not resume per-function repair
as the main strategy.

## Schedule reality

The user's 1–2 week expectation is treated as a **first-frame spike**, not a
finished port:

- **Week 1:** donor spike, E32 frontend, boot-path lift, runtime skeleton.
- **Week 2:** HLE boot, renderer boundary, first frame.
- **Week 3–5:** playable slice, input/audio, level transitions.
- **Week 6–12+:** full game, Android, modern features.

A full native modern port in two weeks would require an existing engine whose
game-specific layer is already solved. That is why BOTW was fast: it inherited
LAS. This project must build the ARM32 recompilation engine and the N-Gage HLE
boundary, so the first-frame target is the honest two-week goal.

## Stop conditions

Stop and ask the user before:

- relicensing the project to GPLv3 to reuse EKA2L1 code;
- committing generated game code or assets;
- deleting the manual path or its evidence;
- promising a feature (widescreen/internal resolution) that the renderer
  experiments have not validated;
- changing the target platform or dropping Linux-first.
