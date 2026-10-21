# The N-Gage QD system ROM — what it is, and what it blocks

## Why we want it

The game imports three libraries it does not ship:

| DLL | UID3 | Imports |
| --- | --- | --- |
| `runtime.dll` | 0x2000107A | 4 |
| `ngiutil.dll` | 0x2000106B | 3 |
| `ArenaEnv.dll` | 0x2000106D | 2 |

They live in the phone's read-only **Z: drive** (the N-Gage "Arena" engine).
The game also reaches ~52 virtual methods through them, which is the surface
a new renderer has to reproduce.

## What we have

`roms/RH2941.0C1` — the official Nokia RH-29 v04.10 **MCU flash image**
(18.4 MB) and `roms/RH2941.026` (1.4 MB), from the official firmware
package. The Z: drive is *inside* the MCU image: the directory tree is
present, with UCS-2 paths such as `\system\libs\` at 0x43EBF2.

## Why it is not straightforward

* The file is a **flash chip image** in Nokia's pre-ROFS "WD2" container
  (it begins with a `WD2 ALGORITHM` descriptor). EKA2L1's tooling
  (`fpsx.cpp`, `rofs.cpp`) covers the *newer* S60v3+ firmware formats, not
  this one.
* EKA2L1's own loader (`src/emu/loader/src/rom.cpp`) wants an
  **already-dumped** ROM — the output of the "Symbian Dumper" tool run on
  the device — not an official firmware file.
* The ROM's directory is **wildcard-compressed**: file names are not stored
  literally but as patterns (e.g. `ecommm*.ldd` alongside specific names),
  so a plain name scan for `euser.dll` finds nothing.

## What we now have (progress)

A valid N-Gage **1.0** (NEM-4, Symbian OS 6.1) `SYM.ROM` was obtained and
fully parsed:

* `tools/rom_zdrive.py` — reads the Z: drive directory tree. The tree uses
  Symbian's *compressed* form: names are stored as short patterns
  (`EUser.d` + extension) rather than literally, so a plain name scan finds
  nothing. Normal entries parse cleanly.
* `tools/rom_extract_modules.py` — finds every module by scanning for the
  100-byte `rom_image_header` and rewrites each as a standard 124-byte
  on-disk E32 image, so the rest of the toolchain can read it.
  **584 modules extracted** from the ROM, including `euser.dll`
  (UID3 `0x100039E5`, 215 KB of code) and `drtaeabi.dll`.

The QD engine UIDs (`0x2000107A` `runtime`, `0x2000106B` `ngiutil`,
`0x2000106D` `ArenaEnv`) are **absent** — they are N-Gage 2.0 / Symbian 7.0
libraries, and this ROM is the 1.0 / 6.1 generation.

## What would unblock it

Any one of:

1. A **dumped `SYM.ROM`** for the N-Gage QD (RH-29) — the format EKA2L1's
   device installer accepts. This is the single most useful artifact.
2. An EKA2L1 **"device dump"** package (ROM + RPKG) for RH-29.
3. A **pre-extracted Z: drive** (any archive of `\system\libs` from an
   N-Gage QD).

## Is it required for the port?

**No.** The core mechanics — physics, scoring, level flow, camera, the
whole action system — are the game's own code, and all of it is in
`Bounce3D.exe`, fully decompiled. The assets ship with the game and their
loaders are in the game too.

The ROM would only give a **reference** for the engine behaviour that the
port replaces, letting us compare side by side. It improves fidelity
verification; it does not gate the port.
