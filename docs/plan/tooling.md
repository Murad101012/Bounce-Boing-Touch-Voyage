# Tooling research and decisions

## Decision summary

| Need | Choice | Why |
| --- | --- | --- |
| ARM/Thumb/VFP → C engine | **fork/adapt `3dsrecomp`** (MIT) | same ARMv6K family, emits C, context/host ABI, interpreter fallback, differential verify |
| 3DS runtime assumptions | replace | our target is E32/Symbian, not 3DS |
| E32 metadata | existing `tools/e32parse.py`, `e32toelf.py`, `rtti.py` | already proven on this package |
| Function boundaries/names | Ghidra `INDEX.tsv`, RTTI, data pointers | existing corpus is a map, not the runtime |
| Interpreter oracle | Zakuro ARM interpreter (MIT) via `3dsrecomp` verify; Unicorn (GPLv2) dev-only if needed | compare registers/flags/memory |
| Fallback interpreter | use during bring-up only | avoid stopping on one unknown instruction |
| Graphics | recompiled `NRenderer16` + 3-function `scppnwdl` HLE | smallest faithful boundary |
| Windowing | SDL3 | installed, Linux + Android, LAS/BOTW direction |
| Build | Makefile orchestration + CMake for runtime | keeps existing pipeline, fits NDK |
| Host compiler | clang or gcc | both installed |
| Android | NDK + Gradle + SDL3 | standard path |

## Primary donor: `3dsrecomp`

Repository: <https://github.com/fearkov/3dsrecomp>
Licence: MIT (declared in `Cargo.toml`; no separate `LICENSE` file)
Related runtime/interpreter: <https://github.com/fearkov/zakuro> (MIT)

Why it fits:

- It targets **ARMv6K** (3DS ARM11 MPCore). N-Gage 2.0 devices are ARM11/
  ARMv6-class. This is much closer than the AArch64 LAS lifter.
- `src/codegen/` emits C for **ARM, Thumb and VFP**, including conditional
  execution, flags, memory, `ldm`/`stm`, `svc`, and uncommon-instruction
  fallback.
- `abi/recomp.h` defines a clean host interface:
  - `Context` with `r[16]`, flags, thumb, VFP, TLS, budget, exit;
  - 4 KiB read/write page tables;
  - `lookup` for indirect dispatch;
  - `interpret` for one-instruction fallback;
  - `svc` exits.
- `verify.rs` runs recompiled functions against Zakuro's interpreter from the
  same state and compares registers, flags and memory. This is exactly the
  verification model we need.
- It has an interpreter-hint loop: run, record addresses that had to be
  interpreted, add them as seeds, rebuild.

What is 3DS-specific and must be replaced:

- `rom.rs`, `image.rs`, `cro.rs` (NCCH/CRO parsing).
- 3DS memory map, module loading, service assumptions.
- `discover.rs` seeds that depend on 3DS headers/exports; keep the algorithm,
  replace the seed sources with E32/RTTI/Ghidra.
- The host runtime and its services.
- `port.rs`/Cargo wrapper; our runtime is C/SDL3/HLE.

### Integration strategy

1. Vendor the MIT code under `tools/armlift/` with attribution and the upstream
   commit hash.
2. Add an E32 frontend and a thin adapter that supplies code/data ranges,
   entry points and seeds.
3. Keep the `Context`/`Host` ABI initially; implement our own host callbacks.
4. Compile generated C with the host compiler into `libgame`.
5. Use the verify feature against Zakuro early; do not wait for the full game.

### If adaptation stalls

Time box: 2 days for P1. If the codegen cannot be separated from 3DS
assumptions in that time, fall back to:

- write a minimal lifter with the same ABI, using GBA-Recomp/N64Recomp as
  architecture references; or
- evaluate the EKA2L1 baseline for a playable stopgap while continuing the
  static work.

Do not rewrite a full ARM decoder from scratch before trying the donor.

## Reference recompilers

### GBARecomp (`mstan/gbarecomp`)

Repository: <https://github.com/mstan/gbarecomp>
Licence: repository metadata says NOASSERTION; check before copying code.

Useful ideas:

- function finder keyed by `(address, mode)` so ARM and Thumb coexist;
- direct-call return idiom using the host C stack;
- always-on trace ring buffer for post-mortem diagnostics;
- interpreter/self-healing tier for unresolved code;
- sharded generated C++ and CMake output;
- coverage/acceptance checks.

Its ARMv4T coverage is older than our target, and the licence is unclear. Use
as a design reference, not a code source unless clarified.

### GBA-Recomp (`JRickey/gba-recomp`)

Repository: <https://github.com/JRickey/gba-recomp>
Licence: Apache-2.0 (per repository page).

Useful ideas:

- Rust toolkit: custom ARMv4T/Thumb decoder → IR → C11;
- per-game `gamedb.sqlite` function map keyed by ROM hash;
- differential `runc`/`verify` commands;
- “boundaries, not guesswork” function maps;
- no JIT.

Its ARMv4T ISA is simpler than ARMv6; use for IR/emitter structure and
function-map workflow.

### N64Recomp (`N64Recomp/N64Recomp`)

Repository: <https://github.com/N64Recomp/N64Recomp>
Licence: MIT.

Useful ideas:

- static recompilation into C for any platform;
- function lookup/overlays and jump-and-link-register handling;
- single-file output mode and linker-based function replacement/patches;
- runtime separation from generated code.

MIPS rather than ARM; architecture reference only.

### LAS Recomp / BOTW Android

Repositories:

- <https://github.com/peiikai/LASRecomp>
- <https://github.com/Nycolazs/LASRecomp-Android-Plus>
- <https://github.com/mamcjr/BOTWRecompAndroid>

Useful ideas:

- AArch64 static recompilation + HLE + graphics API translation;
- Android on-device generated-code build;
- page/address-window design for mobile;
- `runtime/hle`, `runtime/platform`, settings, launcher, touch controls;
- function coverage and performance instrumentation.

Not directly reusable: LAS's lifter is AArch64-only, and the engine targets
Switch NSO/NVN. Check the licence before taking any code.

## Emulation references

### EKA2L1

Repository: <https://github.com/EKA2L1/EKA2L1>
Licence: GPLv3.

Use for:

- running the original game as a behavioural oracle;
- capturing reference screenshots and frame sequences;
- checking Symbian/N-Gage HLE semantics (file server, descriptors, timing,
  `scppnwdl`, GLES 1.0);
- understanding the N-Gage platform.

Do **not** link or copy EKA2L1 code into this project unless the whole port is
intentionally relicensed under GPLv3. The initial plan is a separate-process
oracle/reference only.

### Dynarmic / Unicorn

- Dynarmic (used by EKA2L1) is an ARM JIT/interpreter. Useful as an oracle;
  not the shipped runtime. Check its licence before linking.
- Unicorn is GPLv2; install as a **development-only** Python/CLI oracle. Do not
  ship it with the port.

## Metadata and reverse-engineering tools

Existing in this repository:

- `tools/ngage_extract.py` — MIME package.
- `tools/sisparse.py` — SISX extraction.
- `tools/e32parse.py` — E32 header/imports/exports/sections/CPU.
- `tools/e32toelf.py` — ELF32 ARM view, import stubs, relocation/IAT metadata.
- `tools/rtti.py` — classes, vtables, slot names.
- `tools/mkglobals.py`, `tools/mkabi.py`, `tools/fixctors.py`,
  `tools/callsites.py` — manual-path generators; useful for maps, not runtime.
- `build/elf/*.rtti.json`, `build/addrmap.tsv`, `build/decompiled/*/INDEX.tsv`.
- Vendored Ghidra 12.1.4 (`vendor/`), REA integration.

Ghidra's role:

- function boundaries, names, RTTI, data references, import analysis;
- **not** the C runtime. Ghidra's decompiled C has known convention errors and
  is the thing this plan moves away from.

Capstone:

- installed, 5.0.7;
- used by existing Python tools and useful for call-site analysis;
- fast enough for instruction classification, but the Rust lifter should use
  its own decoder/codegen for emission.

## Build and platform tools

Installed on this machine:

| Tool | Version/status |
| --- | --- |
| clang | 23.1.3 |
| gcc | 16.2.1 |
| cmake | installed |
| SDL2 | 2.32.74 |
| SDL3 | 3.4.18 |
| Capstone | 5.0.7 |
| Unicorn | not installed |
| Zig | not installed |
| Android SDK | `/opt/android-sdk` present |
| Ghidra | 12.1.4 vendored |
| Python | existing tools run under `python3` |

Choices:

- **SDL3** for the new runtime. It is installed and is the LAS/BOTW Android
  direction. Keep the SDL2 host as a reference for the manual path.
- **OpenGL/GLES** only when needed. The first renderer path is a software
  framebuffer; SDL3 texture streaming is enough. A GLES/GL path comes with
  modern scaling/AA or a future N3D HLE renderer.
- **CMake** for the runtime and Android; the top-level `Makefile` orchestrates
  metadata/lift/build. This avoids fighting the existing pipeline and fits the
  NDK.
- **Zig** is optional. The host clang/gcc and NDK are sufficient; do not add a
  toolchain dependency unless cross-compilation becomes painful.

## Function-map acceleration

The fastest route to coverage is not guessing every function by hand. Use:

1. Ghidra `INDEX.tsv` + RTTI vtables + data pointers as initial seeds.
2. Direct-call closure from the loader/entry.
3. Interpreter hints: record every address interpreted at runtime; add as
   seeds; rebuild.
4. Coverage report: functions executed, instructions lifted, fallback count.

This is the GBARecomp/3dsrecomp workflow and is the main reason the project can
close coverage quickly.

## Licence hygiene

- Keep `third_party`/`tools/armlift` attribution and upstream commit hash.
- Generated game code and game assets never enter git.
- EKA2L1 is GPLv3; do not copy its code into the MIT/self-contained runtime
  without a deliberate relicensing decision.
- Unicorn is GPLv2; dev-only oracle, not shipped.
- 3dsrecomp and Zakuro are MIT; retain notices.
- N64Recomp is MIT; GBA-Recomp is Apache-2.0; check `mstan/gbarecomp` before
  copying.

## Tool decisions to revisit at gates

- P1: whether 3dsrecomp codegen adaptation works.
- P3: whether Zakuro or Unicorn is the better oracle for ARMv6.
- P4: whether `scppnwdl` HLE is enough or a GLES layer is actually needed.
- P5: whether the software renderer is fast enough on Android.
- P6: whether a modern N3D HLE renderer is worth building.
