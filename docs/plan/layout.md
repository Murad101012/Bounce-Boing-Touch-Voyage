# Proposed repository and build layout

This is the target layout. Only the `docs/plan/` folder and the archived manual
plan have been created so far. The source folders below are **planned**, not
present yet.

## Target tree

```text
.
├── PLAN.md                     # short master plan + links
├── AGENTS.md                   # working rules
├── README.md                   # project overview
├── Makefile                    # orchestrates metadata/lift/runtime targets
├── docs/
│   ├── plan/                   # this plan set
│   │   ├── README.md
│   │   ├── architecture.md
│   │   ├── lifter.md
│   │   ├── graphics.md
│   │   ├── workflow.md
│   │   ├── tooling.md
│   │   ├── layout.md
│   │   ├── risks.md
│   │   └── archive/
│   │       └── manual-decomp-plan.md
│   ├── formats/                # recovered format/API facts
│   ├── port-surface.md
│   ├── port-organs.md
│   ├── porting-playbook.md     # legacy manual path, paused
│   └── platform-fidelity.md
├── tools/
│   ├── e32parse.py             # existing
│   ├── e32toelf.py             # existing
│   ├── rtti.py                 # existing
│   ├── ngage_extract.py        # existing
│   ├── sisparse.py             # existing
│   ├── armlift/                # planned: Rust lifter/fork adapter
│   │   ├── Cargo.toml
│   │   ├── src/
│   │   │   ├── main.rs
│   │   │   ├── e32.rs          # E32 -> normalized image
│   │   │   ├── discover.rs     # seeds/closure/data pointers
│   │   │   ├── codegen/        # adapted 3dsrecomp ARM/Thumb/VFP emitter
│   │   │   ├── verify.rs       # differential oracle harness
│   │   │   └── report.rs       # coverage/manifest output
│   │   └── THIRD_PARTY.md      # 3dsrecomp MIT attribution/commit
│   └── verify/                 # planned: oracle scripts/py helpers
├── src/
│   ├── recomp/                 # planned: static runtime
│   │   ├── runtime/
│   │   │   ├── cpu.c/h         # Context helpers/flags
│   │   │   ├── memory.c/h      # page tables, guest heap/stack, faults
│   │   │   ├── dispatch.c/h    # address -> Code lookup
│   │   │   ├── loader.c/h      # E32 image + relocations + imports
│   │   │   ├── thread.c/h      # guest threads/TLS/scheduler
│   │   │   └── trace.c/h       # logs, coverage, watchpoints
│   │   ├── hle/
│   │   │   ├── abi.c           # ARM EABI/C++ runtime
│   │   │   ├── libc.c
│   │   │   ├── libm.c
│   │   │   ├── pthread.c
│   │   │   ├── euser.c
│   │   │   ├── libstdcpp.cpp
│   │   │   ├── file.c          # efsrv/ngifilemanager
│   │   │   ├── platform.c      # runtime/ngiutil/ArenaEnv
│   │   │   ├── scppnwdl.c      # 3 pixel-layer ordinals
│   │   │   └── audio.c
│   │   ├── render/
│   │   │   ├── frame.c         # RGB565 surface, scale modes
│   │   │   └── present_sdl3.c
│   │   ├── platform/
│   │   │   ├── linux.c
│   │   │   └── android.c
│   │   ├── main.c
│   │   └── CMakeLists.txt
│   ├── organs/                 # existing manual HLE semantics (reference/reuse)
│   ├── nga/                    # existing math/ABI helpers
│   └── host/                   # existing manual SDL2 host (reference)
├── android/                    # planned: Gradle + NDK app
│   ├── app/
│   └── CMakeLists.txt
├── tests/
│   └── recomp/                 # planned
│       ├── lift/               # per-instruction/function tests
│       ├── oracle/             # differential harness
│       └── boot/               # boot trace/frame comparisons
├── build/                      # generated, git-ignored
│   ├── sis-game/               # extracted game files (existing)
│   ├── elf/                    # E32 -> ELF/RTTI (existing)
│   ├── decompiled/             # Ghidra corpus (existing, map/reference)
│   ├── recomp/
│   │   ├── image.json
│   │   ├── functions.tsv
│   │   ├── imports.json
│   │   ├── coverage.json
│   │   ├── manifest.json
│   │   ├── game/               # generated C (never committed)
│   │   └── verify/
│   └── runtime/                # runtime build outputs
├── ghidra-scripts/             # existing headless decompiler
├── vendor/                     # pinned Ghidra, git-ignored
└── game.n-gage                 # input package
```

## What is committed

- `PLAN.md`, `AGENTS.md`, `README.md`, `Makefile`.
- `docs/`.
- `tools/` (Python parsers, Rust lifter source, attribution).
- `src/recomp/` runtime source.
- `src/organs/`, `src/nga/`, `src/host/` (existing; kept until the new runtime
  replaces them).
- `android/`, `tests/`.
- No generated game C, no compiled objects, no game assets, no extracted
  binaries.

## What is generated and ignored

Already ignored:

- `build/`, `vendor/`, `src/legacy/`, `*.o`, `*.stamp`, `__pycache__/`, `roms/`,
  `tmp/`.

Add later if needed:

```gitignore
build/recomp/
build/runtime/
android/.gradle/
android/app/build/
*.apk
*.a
*.so
```

Do not ignore the source tools or the runtime.

## Build flow

```text
game.n-gage
  -> existing make all
  -> build/sis-game/*.exe,*.dll + build/elf/*.elf,*.rtti.json
  -> make recomp-image
  -> build/recomp/image.json + code/data blobs
  -> cargo run -p armlift -- ...
  -> build/recomp/game/*.c + manifest/coverage
  -> cmake/ninja (Linux) or NDK (Android)
  -> build/runtime/ngage-recomp
```

The top-level `Makefile` should keep the existing targets working and add the
new ones. It should not require Ghidra for the recompilation path after the
metadata is generated; Ghidra is a developer/analysis dependency.

## Naming

- Guest functions: `fn_XXXXXXXX` (address without `0x`).
- Guest data: `data_XXXXXXXX`.
- HLE functions: `hle_<module>_<ordinal>_<name>` where the name is known.
- Runtime entry points: `rt_*`.
- Generated files: `codeNNN.c`, never hand-edited.
- Manifest keys use guest addresses as hex strings.

## Cross-platform notes

- Guest pointers are `uint32_t` on every host.
- Host pointers are `uintptr_t`.
- Never store a host pointer in guest memory.
- Page table size is fixed (2^20 entries); allocate once.
- On Android, keep the guest arena and generated code in the app process; no
  JIT or executable guest memory is required.
- The same generated C must compile for x86-64 Linux and arm64 Android. Avoid
  host-endian or host-pointer-width assumptions.

## Migration from the manual layout

- Keep `src/organs`, `src/nga`, `src/host` until the new runtime passes P5.
- Move reusable logic into `src/recomp/hle` only when it is re-wrapped in ARM
  ABI and covered by a test.
- Keep the old `build/boot-harness` and manual commands working as a fallback
  oracle.
- Do not delete the legacy corpus or scripts; they are the map and the
  regression evidence.
