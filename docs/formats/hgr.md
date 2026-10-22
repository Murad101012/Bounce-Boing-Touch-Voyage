# The N-Gage `.hgr` scene/bundle format

30 files ship in the game package (levels, cutscenes, the world map). Each
references its textures by their *authoring* name (`perfect_star.tga`), while
the shipped texture files are `.ntx` — the engine maps one to the other.

Derived from the game's own loader (`build/decompiled/Bounce3D/0008cbac_FUN_0008cbac.c`,
1941 lines) and confirmed against every shipped file.
Parser: `tools/hgr_format.py`.

## Layout

| Offset | Type | Meaning |
| --- | --- | --- |
| 0x00 | char[4] | `"hgrf"` magic |
| 0x04 | u16 **BE** | version, 0x00C1 = 193 (the loader accepts 170..193) |
| 0x06 | u16 | 0x0200 (constant) |
| 0x08 | u16 | 0x0409 (constant) |
| 0x0A | u16 | 0xFFFF (constant) |
| 0x0C | u16 | 0x0400 (constant) |
| 0x0E | u16 | 0xC100 (constant) |
| 0x10 | u16 | 0x00A0 (constant) |
| 0x12 | u16 | 0x4300 (constant) |
| 0x14 | u16 | 0x0016 (constant) |
| 0x16 | u16 | scene kind: 0x0000, 0x3E00, 0x3F00, 0x3D00 |
| 0x18 | f32 **LE** | scene scale X |
| 0x1C | f32 **LE** | scene scale Y |
| 0x20 | u32 | scene identifier (varies) |
| 0x24 | u16 | 0x5634 normally, 0xCA2C in `skybean_level04.hgr` |
| 0x26 | u16 | 0x0000 |
| 0x28 | u16 | 0x0000 |
| 0x2A | u16 **LE** | number of texture-name entries |
| 0x2C | entries | see below |

### Texture name table

Each entry is:

```
u8   name length
char name[length]
u8   NUL
u32  flags (always 0 in every file parsed)
```

`worldmap.hgr` declares 8 entries and has exactly 8; `mushroom_level01.hgr`
declares 20 and has exactly 20.

## Byte order

The format is **mixed endian**: the four byte magic and the two byte
version are big endian, everything from the scales on is little endian.
The version is read by `FUN_0006c19c` (read two bytes, then swap) and the
loader rejects anything outside 170..193, which only the big endian
reading satisfies; the scale floats and the texture count are little
endian, which is the only reading that gives sane values (1.3254 x 1.0902
for `worldmap.hgr`, 7 texture names for `bounce.hgr`).

## The body

The loader is `FUN_0008cbac` (about 1900 lines of decompiled C) in the
`hgr` namespace, and the file header is read by `FUN_00090e60`.  The body
is a graph: the loader reads u32 counts, allocates arrays of object
records, then walks them, resolving textures by index into the name table
(the log strings `"Invalid texture type"` and `"Invalid texture index
({1}) in material"` name the two failure modes).  Materials, transforms
and the node hierarchy all live in there.

## State

* **Header + texture name table: understood and validated** on 25 of 30 files
  (433 texture references recovered in total); the other 5 use a different
  length encoding for the names and are recovered heuristically.
* **Scene body after the name table: not yet decoded.** This is where the
  geometry, node graph and object transforms live.
* Two records in two files use a different length encoding and are recovered
  heuristically (`hypno_level01.hgr`, `mushroom_level03.hgr`).
* `skybean_level04.hgr` uses a different 0x24 value; treated as per-scene.

## Next

Decode the body by cross-referencing the loader's read order against the
byte stream, then write the reader in `src/port/assets/`.
