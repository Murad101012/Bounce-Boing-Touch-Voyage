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

What the body starts with:

```
u16   a constant, zero in every file
u16   the number of objects
      per object:
        u8    name length
        char  name[]
        u8    NUL
        u8    texture name length
        char  texture name[]
        u8    NUL
        u32   zero
u16   the number of materials
      per material:
        u8    name length
        char  name[]          ("BASEMAP")
        u8    NUL
        u8    a per file value
        u16   the number of parameters
        per parameter:
          u8    name length
          char  name[]        ("AMBIENTC", "DIFFUSEC", "SPECULARC",
                               "SHININESS", ...)
          ...   the value: three big endian floats for a colour
```

Note that the *body* uses big endian floats (the file is full of
`3f 80 00 00`, which is 1.0f the big endian way round - 22465 of them),
while the header's scale floats are little endian.

## Why the format does not have to be decoded

The scene loader is the *game's own code*, and it is already in the
decompiled corpus.  The port does not need a Python `.hgr` parser: it
needs the small reader interface the loader talks to, implemented over a
file.  That reader has 32 vtable slots, of which only a handful do
anything:

| slot | what it does |
| --- | --- |
| +0x18 | read N raw bytes |
| +0x20 | read a u8 |
| +0x30 | read a u32, raw (little endian) |
| +0x34 | read a u32, byte swapped (the file is big endian) |
| +0x38 | read a u16, byte swapped |

So the port replaces the reader, the renderer back end and the OS layer,
and lets the game's own loader run unchanged.

## State

* **Header + texture name table: understood and validated** on 25 of 30 files
  (433 texture references recovered in total); the other 5 use a different
  length encoding for the names and are recovered heuristically.
* **Scene body after the name table: not yet decoded.** This is where the
  geometry, node graph and object transforms live.
* Two records in two files use a different length encoding and are recovered
  heuristically (`hypno_level01.hgr`, `mushroom_level03.hgr`).
* `skybean_level04.hgr` uses a different 0x24 value; treated as per-scene.

## Prim vertex layout (planar)

A prim header is: `vtx:i32be, idx:i32be, nfmt:u8`, then per format two
BE-length-prefixed strings (`DT_*`, `DF_*`), then `mat:u16be, ptype:u16be`,
`posSB:4xf32be` (scale, bx, by, bz), `uvSB:4xf32be`. Vertex data is
**planar, not interleaved**: the DT_POSITION block first (`vtx` × 6 bytes
of `<hhh` for V3_16; local float = base + scale·raw), then the DT_TEX0
block (`vtx` × 4 bytes `<HH` for V2_16, 0..16383-ish), then `idx` u16le
indices, then a bone-count byte. `tools/repair_hgr.py` is the reference
decoder (`repair_prim_uvs`: UVs at `data_off + vtx*6`). World transform:
node 12-float matrices (BE) composed root→leaf; in `skybean_level05`
worldX~localX, worldY~-localZ (height), worldZ~localY (lateral).
`tools/check_skybean_ramps.py` decodes `col_hill03/04` as a worked example.

## Next

Decode the body by cross-referencing the loader's read order against the
byte stream, then write the reader in `src/port/assets/`.
