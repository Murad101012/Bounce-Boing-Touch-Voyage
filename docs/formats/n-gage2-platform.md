# The N-Gage 2.0 platform API (runtime / ngiutil / ArenaEnv)

`Bounce3D.exe` (the game) links three N-Gage platform DLLs, all of which
ship inside the N-Gage 2.0 client package.  They are *not* part of stock
S60v3, and they are not the N-Gage 1.0 "QD" runtime.

## Import surface

From the game's E32 import table (`tools/e32parse.py`):

| DLL | package UID | ordinals | call sites in the game |
|-----|-------------|----------|------------------------|
| `runtime`    | `0x2000107A` | 9, 10, 11, 12 | 13 / 224 / 25 / 1205 |
| `ngiutil`    | `0x2000106B` | 13, 14, 17     | 199 / 2302 / 51 |
| `ArenaEnv`   | `0x2000106D` | 1, 2           | 20 / 501 |

The remaining imports are the ordinary S60v3 / Open C stack: `libc` (49),
`libm` (16), `libstdcpp` (7), `libz` (1), `libpthread` (11), `euser` (10),
`dfpaeabi` (23), `drtaeabi` (231), `drtrvct2_2` (5), plus the game's own
`BBVdl` (3).

## Semantics

Recovered from the call sites with `tools/callsites.py`, which resolves the
`ldr pc, [pc, #-4]` import thunks and prints the register setup of every
call.  All of the maths functions take and return **IEEE-754 single
precision floats** passed in general purpose registers: the game contains
no VFP instructions at all, so the platform DLLs do every floating point
operation.

> **Corrected 2026-10-28.** `runtime#10` is not a timer. It converts a
> soft-float value in `eax` to a 32-bit integer; the old timestamp reading
> came from decompiled calls that discarded the argument. See
> [../porting-playbook.md](../porting-playbook.md) for the current boot
> context.

| symbol | signature | meaning | evidence |
|--------|-----------|---------|----------|
| `runtime#9`  | `(double, double)` | double-precision formatting helper | called with `DBL_MAX` (`0x7FEFFFFFFF...`) as the second double inside the number formatter `FUN_000662e4` |
| `runtime#10` | `(float) -> int32` | **float-to-int32 conversion** | 224 call sites; `FUN_0008cbac` feeds it the `1.0f` perspective-correction value, and other sites use the result as an array index or percentage. Earlier "tick timer" reading was wrong. |
| `runtime#11` | `(float) -> int16` | float to integer conversion | used by `FUN_00061cb8` to narrow a float into a short/byte |
| `runtime#12` | `(float, float) -> float` | **add** | `FUN_00079350` sums four products into one value |
| `ngiutil#13` | `(float, float) -> float` | **divide** | `FUN_000181fc` computes ratios; earlier "subtract" reading was wrong |
| `ngiutil#14` | `(float, float) -> float` | **multiply** | `FUN_00079350` computes `a[i] * b[i]` for a 4x4 matrix times vector |
| `ngiutil#17` | `(float, float) -> float` | divide-family; distinction from #13 unresolved | 51 call sites; implemented as divide, but the two ordinals have not been behaviourally separated |
| `ArenaEnv#1` | - | platform/arena bootstrap | 20 call sites, in the scene setup path |
| `ArenaEnv#2` | `(float, float) -> float` | **multiply** (component-wise scale) | `FUN_000181fc` scales a 3-vector by a matrix row: `f(v.x, m0)`, `f(v.y, m1)`, `f(v.z, m2)` |

The game therefore performs *all* of its 3D arithmetic through the
platform: the identity matrix is written as three `0x3F800000` (1.0f)
words, and every dot product is a chain of `ngiutil#14` multiplies summed
by `runtime#12`.

## What the platform DLLs are (and are not)

The N-Gage 2.0 client package `NGageInstaller.sisx` (package UID
`0x20003B78`) can be downloaded from the public mirrors and contains
`ngiutil.dll` and `ArenaEnv.dll` with exactly the package UIDs the game
imports.  **Those copies are a different generation**: their export tables
hold descriptor/string helpers (`ngi::CNAFNameValue`, `TDesC`-style
operations) and Arena bootstrap/shutdown, not the maths API the game
calls.  The DLLs the game was linked against are an earlier or later
revision of the same package UIDs.

Two consequences for the port:

* The Arena (online) parts are dead weight -- `ArenaEnv#1`/`#2` are maths,
  not networking -- so the online feature set really is confined to the
  `NAF*` / `ngi*` client libraries that the *game* never links.
* The maths API has to be reimplemented; it is four float operations,
  two float-to-int conversions (`runtime#10` to int32, `runtime#11` to
  int16), and the double formatter `runtime#9`.

## E32 export table format

The export address table of a Symbian E32 is an array of `export_dir_count`
absolute code addresses at `export_dir_offset`, with the count stored in the
word immediately before it.  The low bit of each address is a flag: a set
bit means the function is built as **Thumb** code, a clear bit means ARM.
Most N-Gage platform exports are Thumb.

```
export_dir_offset-4 : u32  count
export_dir_offset   : u32  count * absolute address (bit 0 = Thumb)
```

There is no name table in these DLLs, so the exports can only be addressed
by ordinal.

## E32 compression

`compression_type == 0x101F7AFC` images use Symbian's *non-standard* gzip:
the code-length alphabet is stored with a permuted run-length encoding
that no standard inflater accepts.  `tools/flate/` builds a small
decompressor around EKA2L1's inflater; `tools/e32_uncompress.py` uses it to
rewrite a compressed E32 as a plain one so the normal E32 tooling can
consume it.

## Tools

* `tools/rofs_extract.py` - read the Z: drive out of an S60v3 `.fpsx`
  firmware (FPSX container -> ROFS/ROFX image -> directory tree).
* `tools/e32_uncompress.py` - inflate a compressed E32 into a plain one.
* `tools/flate/` - the non-standard gzip decompressor.
* `tools/callsites.py` - show the register setup of imported calls.
