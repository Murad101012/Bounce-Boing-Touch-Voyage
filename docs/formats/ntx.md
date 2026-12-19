# The N-Gage `.ntx` texture format

222 files ship in the game package.  The `.hgr` scenes refer to them by
their *authoring* name (`perfect_star.tga`), while the shipped files are
`.ntx`.

Derived from the shipped files themselves and validated against all 222:
every one of them is exactly `header + palette + pixels`, with no
padding, no compression and no trailing data.

Parser: `tools/ntx_format.py` (it can also export a texture to PNG with
`--png <dir>`).

## Layout

All scalars are little endian.

| Offset | Type | Meaning |
| --- | --- | --- |
| 0x00 | u16 | format version, always `0x0104` |
| 0x02 | u16 | width in pixels |
| 0x04 | u16 | height in pixels |
| 0x06 | u16 | 7, 15 or 16 - the source bit depth the texture was authored at |
| 0x08 | u16 | palette entry count; zero means the image is not paletted |
| 0x0A | u32 | flags (0 or 1) |
| 0x0E | u16[] | the palette, `count` entries, only when the count is not zero |
| … | bytes | the pixels |

The pixel data is:

* **paletted** (`count != 0`): one byte per pixel, an index into the
  palette.  `width * height` bytes.
* **direct** (`count == 0`): two bytes per pixel, packed **ARGB4444**
  (the same packed format as a palette entry). `width * height * 2`
  bytes.

## The palette and direct pixels

Each palette entry, and each direct pixel, is **ARGB4444**:

```
  bits 15..12  alpha   (0..15)
  bits 11..8   red
  bits  7..4   green
  bits  3..0   blue
```

The colour channels scale by sixteen, which lands exactly on the 0..240
range the device used for every channel - the same range the N-Gage's own
`N-Vision` framebuffer had.

The interpretation is confirmed by `Nokia_splash_Eng_QVGA_new.ntx`, whose
palette is a white background (240,240,240) with the logo in Nokia blue
(16,48,192) and the anti-aliased edges in greys.

## State

* **Solved**: the header, the palette and the pixel data are fully
  understood for 218 of the 222 files.
* Four files (`load_juice.ntx`, `load_straw_end.ntx`, `load_straw_loop.ntx`,
  `upsell_three.ntx`) are exactly one byte longer than the layout
  predicts; they are the only ones still unexplained.
* The `flags` word and the `depth` field are not yet tied to anything the
  renderer does.
