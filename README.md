# Bounce Boing Voyage — N-Gage 2.0 (Symbian) reverse engineering

Target: `game.n-gage` — a Nokia N-Gage 2.0 QD title, *"Bounce Boing Voyage"*
(GameUID `0x2000AFC0`, v1.0.0, built 2008-07-11).

The goal is a readable reconstruction for a personal port. The pipeline below
turns the shipped package into C-like source.

```
game.n-gage ──MIME──▶ *.sis ──SISX──▶ *.exe/*.dll ──E32──▶ *.elf ──Ghidra──▶ *.c
```

---

## Quick start

```bash
make check        # verify toolchain (java, ghidra, node)
make all          # run the whole pipeline (~2 minutes)
```

`make all` is idempotent and re-runnable; every stage is derived from
`game.n-gage`. `make clean` removes `build/`; `make distclean` also removes
the vendored Ghidra.

If the machine was wiped and `vendor/` is gone:

```bash
make ghidra       # re-downloads the pinned Ghidra 12.1.4 and verifies it
```

---

## Layout

| Path | Contents |
| --- | --- |
| `game.n-gage` | The original, untouched input package |
| `tools/` | Python parsers (see below) |
| `ghidra-scripts/` | Ghidra headless script that decompiles every function |
| `vendor/ghidra_12.1.4_PUBLIC/` | Pinned decompiler backend (not in git) |
| `build/ngage-parts/` | Retailer XML + the two SIS installers |
| `build/sis-game/` | The extracted game files |
| `build/elf/` | ELF32 ARM images + `rtti.json` class/vtable map |
| `build/decompiled/` | One `.c` per function + `INDEX.tsv` |

---

## The formats

### 1. `.ngage` — N-Gage distribution package

Not a binary: a `multipart/mixed` MIME document.

```
Content-Type: multipart/mixed; boundary="KBoundary"
--KBoundary  Content-Type: text/xml         Content-ID: <RetailerInfo>
--KBoundary  Content-Type: application/sis  Content-ID: <Metadata>
--KBoundary  Content-Type: application/sis  Content-ID: <Game>
```

`tools/ngage_extract.py` splits the parts. The `Metadata` SIS carries the
store listing (icons + `metadata.xml`); the `Game` SIS carries the game.

### 2. `.sis` — Symbian OS 9.x installer (SISX)

Type-Length-Value encoded. Every field is `type:u32, length:u32, body`,
padded to a 4-byte boundary. The root is `SISContents` (type 12) holding a
deflate-compressed `SISController` (the manifest) and a `SISData` section
(the file payloads). Field-type IDs are in `tools/sisparse.py`.

Two things the published spec does not spell out, both verified against this
package:

* `SISFileDescription` may carry an **optional `SISCapabilities` field
  (type 41)** between the mime string and the hash. Without handling it the
  whole manifest fails to parse.
* N-Gage packages nest arrays inside arrays
  (`SISData → Array<Array<DataUnit>> → Array<Array<FileData>>`), so arrays
  must be unwrapped recursively rather than read at one fixed depth.

### 3. `.exe` / `.dll` — E32Image

Symbian's proprietary ARM container, **not** ELF. 124-byte header
(`E32ImageHeader`) plus a 32-byte V extension, `"EPOC"` signature at 0x10.

Import table: at `import_offset` a `u32` total size, then per DLL a
`{dll_name_offset:u32, import_count:u32}` header immediately followed by
`import_count` IAT slot offsets. Each IAT slot is 8 bytes:

```
[ordinal:u32][loader-patched function address:u32]
```

The **second** word is the address slot — that is what call sites
dereference. DLL names are Symbian `TFileName` mangled:
`libz{00010000}[10281f2e].dll`, where the bracketed value is the DLL's
UID3 (`euser{000a0000}[100039e5].dll` → UID `0x100039E5`).

### 4. RTTI — class and vtable recovery

The game is C++ compiled with the ARM eabi (Itanium) ABI, so it carries
RTTI. The layout is:

```
typeinfo = { void *vptr; const char *name; }   // name = "9BounceApp"
vtable   = { int32 offset_to_top; typeinfo *ti; fnptr func[]; }
```

`tools/rtti.py` finds the mangled name strings, the typeinfo records that
point at them, and the vtables that point at the typeinfos, then names each
virtual function `Class::vfunc_N`. This recovered **99 classes and 592
functions** — the game's entire object model.

---

## The tools

| Script | Purpose |
| --- | --- |
| `tools/ngage_extract.py` | Split the MIME package into its parts |
| `tools/sisparse.py` | Parse SISX, list and extract embedded files |
| `tools/e32parse.py` | Parse E32Image headers, imports, exports |
| `tools/e32toelf.py` | E32 → ELF32 ARM, with import stubs and symbols |
| `tools/rtti.py` | Recover C++ classes/vtables from RTTI |
| `ghidra-scripts/DecompileAllFunctions.java` | Headless decompile of every function |

`e32toelf.py` rewrites each IAT entry to point at a synthetic `bx lr` stub
in a `.imports` section and gives that stub a symbol, so a decompiler shows
a distinct, named call per import instead of an anonymous ordinal.

---

## What came out

`build/decompiled/<binary>/` holds **3,422 decompiled functions** (0 failures)
across the six shipped binaries, with an `INDEX.tsv` per binary:

| Binary | Functions |
| --- | --- |
| `Bounce3D/` (the game) | 2,057 |
| `NRenderer16_2000afc0/` (Nokia 3D renderer) | 594 |
| `ngifilemanagerfactory_2000afc0/` (N-Gage file I/O) | 459 |
| `BounceBVCrack/` (DRM crack) | 157 |
| `AS_2000AFC0/` (Symbian install stub) | 120 |
| `BBVdl/` (game helper) | 35 |

Named where RTTI allowed it:

```
build/decompiled/Bounce3D/00008cb8_AudioManagerNGI__vfunc_0.c
build/decompiled/Bounce3D/000081ec_GameSaves__vfunc_0.c
```

Recovered class names include the game's scene graph and action system:

```
BounceApp  GameScene  WorldMap  MenuScene  CutsceneScene  DeathScene
PopupScene  UpsellScene  AttractionScene  LoadingScreenScene
PlayerBall  ActiveGameObject  AudioManagerNGI  GameSaves  Achievements
ActionAddScore  ActionAddLife  ActionAddSpeed  ActionBreak  ActionCheckPoint
ActionChangeBall  ActionCounter  ActionDelay  ...
```

Binaries in the package:

| File | Size | Role |
| --- | --- | --- |
| `Bounce3D.exe` | 985,692 | The game |
| `NRenderer16_2000afc0.dll` | 558,496 | Nokia's 3D renderer (N3D) |
| `ngifilemanagerfactory_2000afc0.dll` | 783,120 | N-Gage file I/O |
| `BBVdl.dll` | 3,328 | Game-specific helper |
| `BounceBVCrack.dll` | 11,480 | DRM/licence crack |
| `AS_2000AFC0.exe` | 10,436 | Symbian install stub |

Imports are resolved by ordinal (365 functions across 13 DLLs). Symbian
exports by ordinal only, so the ordinal→name map is the one piece of
external knowledge still missing; `tools/e32toelf.py` accepts an optional
JSON map (`{"euser.dll": {"613": "CExtendedApp::AppMain"}}`) to apply.

Of the 365 import slots, 163 resolve to a genuine IAT entry and are given a
name. The other 202 belong to the ARM C++ runtime (`drtaeabi`) and point
into the RTTI/typeinfo array rather than a real IAT slot; they are left
untouched rather than mislabelled. This costs nothing for the port — a
modern toolchain supplies that runtime.

---

## Port plan

The active plan is **static ARM32 recompilation plus HLE**, in the style of
LAS Recomp and the BOTW Android port. The game's ARM code is translated ahead
of time into C and compiled natively; the original 32-bit data layout, vtables
and asset loaders are preserved in a guest address space; Symbian/N-Gage
services are replaced by HLE.

See [`PLAN.md`](PLAN.md) for the short plan and
[`docs/plan/`](docs/plan/README.md) for the detailed architecture, lifter,
graphics, workflow, tooling, layout and risk documents. The previous manual
decompilation plan is archived at
[`docs/plan/archive/manual-decomp-plan.md`](docs/plan/archive/manual-decomp-plan.md).

The decompiled corpus remains useful as a map and as fallback evidence. Its
scaffold is still built by:

```bash
make legacy        # -> build/legacy/  and  build/legacy-obj/
```

but it is no longer the intended runtime. The key graphics finding is that
`NRenderer16_2000afc0.dll` is a software rasterizer and imports only three
`scppnwdl` pixel-layer functions, so the renderer can be recompiled with a very
small host boundary.

## Asset formats still to decode

The package also carries the game's data, which is needed for a port:

* `*.hgr` — scene/bundle archives (`cutscene_*.hgr`, `*_level0*.hgr`,
  `worldmap.hgr`); the code refers to `hgr::Globals` and reads
  "scene file ... is version {1}.{2}, should be {3}.{4}".
* `*.ntx` — model/texture data (`skybean_snail.ntx`, `wall2.ntx`, …).
* `game.rsc`, `config.xml`, `as.dat`.

---

## REA integration

REA drives the Ghidra provider for this project. The MCP registration
lives in `~/.config/opencode/opencode.jsonc` and points at the vendored
Ghidra:

```json
"mcp": {
  "rea": {
    "type": "local",
    "command": ["/home/darkgreen/.local/node24/bin/rea", "mcp"],
    "enabled": true,
    "environment": {
      "GHIDRA_INSTALL_DIR": "/home/darkgreen/Desktop/LinuxPortDecompile/vendor/ghidra_12.1.4_PUBLIC",
      "JAVA_HOME": "/usr/lib/jvm/java-27-openjdk"
    }
  }
}
```

Restart opencode after changing that. The CLI equivalent of a single
decompilation is:

```bash
GHIDRA_INSTALL_DIR=$PWD/vendor/ghidra_12.1.4_PUBLIC \
JAVA_HOME=/usr/lib/jvm/java-27-openjdk \
rea decompile build/elf/Bounce3D.elf 0x8000
```

## Reference material

* Symbian OS v9.x SIS File Format Specification
  (`cryer.co.uk/file-types/s/sis/softwareinstallsis.pdf`)
* N-Gage / Symbian / E32 / S3E format notes:
  `binarybacktrace.com/formats/n-gage`
* Ghidra 12.1.4 — `NationalSecurityAgency/ghidra`
* REA — `github.com/morluto/rea`
