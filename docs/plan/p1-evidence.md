# P1 evidence — pipeline spike

Date: 2026-10-30

Gate: a real game function is lifted to C, compiled natively, run through the
`Context` ABI, reaches platform imports, and matches an independent ARM
interpreter on registers, flags and touched memory.

Status: **PASS** for `GameMain` (`0x5a240`) across the first 11 import
boundaries. This proves the pipeline, not the runtime; all imports return zero
until real HLE exists.

## Inputs

- `build/sis-game/Bounce3D.exe`, uncompressed E32.
- E32: code `0x8000+0xED87C`, data `0x400000+0x1F4`, bss `0x4C`,
  entry `0x8000`, 365 imports, no exports.
- Donor: `3dsrecomp` at `cec1270db38411f9c02d3f356fc3ed6c3f007424`, MIT.
- Reduced vendored lifter: `tools/armlift/vendor/3dsrecomp`.

## Reproduce

```sh
tools/armlift/build.sh
```

The script builds `armlift`, regenerates `build/recomp/game`, compiles every
generated C file with `gcc -O1`, links `build/recomp/harness`, and runs
`verify.py` for import boundaries 0 through 10.

Manual equivalents:

```sh
cargo build --manifest-path tools/armlift/Cargo.toml --release
tools/armlift/target/release/armlift build/sis-game/Bounce3D.exe \
  --seed 0x5a240 --out build/recomp/game
./build/recomp/harness --dir build/recomp/game --start 0x5a240 \
  --budget 1000000 --stop-import 10
tmp/unicorn-venv/bin/python tools/armlift/verify.py --stop-import 10
```

## Discovery and generation

```text
image: code 0x00008000+0xED87C, data 0x00400000+0x1F4, bss 0x4C,
       entry 0x00008000, 365 imports
discovery: 3189 functions (3189 generated), 795782 code bytes (81.8%),
           9712 literal bytes, 3294 indirect, 8 svc, 8 gaps
```

Generated output: 37 `codeNNN.c` shards, `entries.c` with 35,406 entries,
`functions.h`, `functions.tsv`, `coverage.json`, `image.json`,
`manifest.json`, `text.bin`, `data.bin`, `imports.tsv`, `image.txt`.

Compilation: 38 objects, `gcc -O1 -w -ffp-contract=off -fno-math-errno
-fno-strict-aliasing -fPIC`, linked with `-lm`.

## Differential result

`verify.py` maps the same image and stack in Unicorn, patches all 365 IAT slots
to synthetic stubs at `0x70000000`, stops at the requested stub, and compares
`r0`–`r15`, NZCV, 256 bytes below the stack pointer, and the 576-byte
data+bss region. The lifted harness uses identical stub and page-table rules.

Import boundaries 0–10 all report `PASS`.

| Stop | Import reached at | Callsite |
| --- | --- | --- |
| 0 | `libc_ord397` | `0x5A250` |
| 1 | `libc_ord216` | `0x5A25C` |
| 2 | `libc_ord31` | `0x5A260` |
| 3 | `libc_ord361` | `0x64DF0` |
| 4 | `libc_ord361` | `0x64DF0` |
| 5 | `libc_ord361` | `0x64DF0` |
| 6 | `libstdcpp_ord992` | `0x59C6C` |
| 7 | `ArenaEnv_ord1` | `0x5A864` |
| 8 | `runtime_ord9` | `0x5A868` |
| 9 | `runtime_ord10` | `0x5A884` |
| 10 | `runtime_ord10` | `0x5A8A0` |

This covers the `GameMain` prologue, the import thunks at `0xcc2f4`,
`0xcc254` and `0xcc28c`, callees at `0x62924` and `0x59bf4`, stack frames,
literal loads, condition flags and the first runtime calls.

At stop 10 the import sees `r0=0x501`, `r1=0x5c`. Returning zero from it and
continuing without stopping eventually faults at guest address `0x5c`, so
`runtime_ord10` is the first semantically significant HLE boundary.

## Caveats

- Import stubs are not HLE. They return `r0=0` and preserve the other
  registers.
- Only `Bounce3D.exe` is lifted. `NRenderer16`, `BBVdl` and the loader modules
  are not through the frontend yet.
- Coverage is 81.8% of bytes by static discovery. The remaining gaps are mostly
  Thumb regions reached only through pointers embedded in code data; seeding
  Ghidra/RTTI addresses without a mode check produces invalid ARM disassembly
  and tens of thousands of spurious `svc` instructions.
- The full corpus is compiled at `-O1`. Donor `-O2` and LTO are not yet tested.
- Unicorn is a development-only oracle (GPLv2) and is not linked into the port.
