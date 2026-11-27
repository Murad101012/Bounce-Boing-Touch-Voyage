# armlift

ARM32 E32 to C lifter and native smoke harness, built on the MIT-licensed
`3dsrecomp` code generator.

## Build

```sh
cargo build --manifest-path tools/armlift/Cargo.toml --release
```

## Generate

```sh
tools/armlift/target/release/armlift \
  build/sis-game/Bounce3D.exe \
  --seed 0x5a240 \
  --out build/recomp/game
```

The output directory contains generated C, `functions.tsv`, `coverage.json`,
`image.json`, `manifest.json`, `text.bin`, `data.bin`, `imports.tsv` and
`image.txt`. These files are generated and must not be committed.

Use `--seed-file <file>` to add one address per line (hex or decimal,
optional `arm`/`thumb` mode, optional `#` comments) and
`--only <address,...>` to emit a reduced set.
`--no-entry`, `--no-pointers`, `--scan-thumb` and `--quiet` are also
available. `--scan-thumb` guesses functions from `push {..., lr}` in unknown
gaps; the donor validates each guess by decoding.

## Build and verify

```sh
tools/armlift/dev.sh instrument
tools/armlift/dev.sh relink
tools/armlift/dev.sh check-loader
tools/armlift/dev.sh trace
tools/armlift/trace_diff.py tmp/dev-trace.log tmp/other-trace.log
```

`dev.sh instrument` re-applies the loader debug prints after regeneration.
`dev.sh relink` recompiles only changed generated C files, then relinks.
`build.sh` remains the authoritative full rebuild.

```sh
tools/armlift/build.sh
```

`build.sh` regenerates the full image, compiles every generated C file, links
`build/recomp/harness`, and runs the Unicorn differential checks for the first
11 import boundaries. It requires the development-only venv at
`tmp/unicorn-venv`.

Set `SCAN_THUMB=1` to discover Thumb functions from validated `push {..., lr}`
guesses. This raises the full-image count from 3,189 to 4,138 functions.

Manual harness run:

```sh
./build/recomp/harness --dir build/recomp/game --start 0x5a240 \
  --budget 100000 --stop-on-import
```

Manual oracle check:

```sh
tmp/unicorn-venv/bin/python tools/armlift/verify.py \
  --stop-import 0
```

The harness stops when a synthetic import stub is reached. Import stubs return
zero in `r0`; they are scaffolding, not HLE. With `--run-imports` and no
`--stop-import`, execution eventually faults at guest address `0x5c`, which
marks where real platform semantics are required.

## Donor and licence

The reduced vendored lifter is under `vendor/3dsrecomp`; see
[`THIRD_PARTY.md`](THIRD_PARTY.md). Game assets and generated game code never
enter git.
