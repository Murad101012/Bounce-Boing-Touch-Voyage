# The N-Gage renderer: `CNRenderer` and the N3D layer

The game ships `NRenderer16_2000afc0.dll` (Nokia's renderer, 594 functions).
Its RTTI names the class **`CNRendererE`** — the "E" suffix is the ROM
exported-class form of `CNRenderer`.

`NRenderer.h` in the N-Gage SDK 6.1 describes the same class one generation
earlier, and `NRenderer.lib` gives its 242 exported symbols with full
Itanium mangling. Together they are a complete specification of the
renderer we have to replace.

## The class

```cpp
class CNRenderer : public CBase
```

It is a **software rasterizer**: a back buffer plus a 16-bit depth buffer,
with function-pointer pipelines selected by render state. Member layout
(in declaration order, so the offsets follow):

| Member | Type | Purpose |
| --- | --- | --- |
| `iBitmap` | `CFbsBitmap*` | back buffer |
| `iDevice` | `CFbsBitmapDevice*` | bitmap device |
| `iGc` | `CFbsBitGc*` | graphics context for the blit |
| `iSize` | `TSize` | back buffer size |
| `iAddress` | `TAny*` | back buffer pixels (movable — see `BeginScene`) |
| `iZbuffer` | `TUint16*` | 16-bit depth buffer |
| `iTextureCLUT` | `TUint16*` | CLUT for paletted textures |
| `iTextureAddress` | `TUint16*` | current texture |
| `iTextureValue` | `TUint` | texture descriptor |
| `iTextureNearest` | `TUint` | nearest-neighbour flag |
| `iTextureMipMapLevel` | `TUint` | mip level |
| `iRenderState` | `TUint` | bitmask, see below |
| `iDepthCompFunc` | `TCompFunc` | depth comparison |
| `iCurrentColor` | `TUint32` | current colour |
| `iColor` | `TUint32` | colour in back-buffer format |
| `iMixFunc` | `TMixFunc` | texture modulation |
| `iMixTable` | `const TUint8*` | custom mix table |
| `iBlendSrcFactor` | `TUint` | blend source factor |
| `iBlendDstFactor` | `TUint` | blend destination factor |
| `iBlendTable` | `TUint8*` | blend table |
| `iDrawTriangleList` | member fn ptr | selected draw pipeline |

## State enums (exact values)

**Render state** (`TRenderState`):

| Flag | Value | GL equivalent |
| --- | --- | --- |
| `EDepthEnable` | 0x0001 | `GL_DEPTH_TEST` |
| `EDepthWrite` | 0x0002 | `glDepthMask` |
| `EColorWrite` | 0x0004 | `glColorMask` |
| `ETextureEnable` | 0x0010 | sampler enable |
| `ETextureColorKey` | 0x0020 | discard by colour key |
| `ETextureMinBilinear` | 0x0040 | min filter = linear |
| `ETextureMagBilinear` | 0x0080 | mag filter = linear |
| `ETexturePerspective` | 0x0100 | perspective-correct |
| `EDoubleSide` | 0x0400 | `GL_CULL_FACE` off |
| `ETextureLocal` | 0x0800 | local vs global texture |
| `ELighting` | 0x1000 | lighting on |
| `ESmooth` | 0x2000 | Gouraud shading |
| `EDithering` | 0x4000 | `GL_DITHER` |
| `EAlphaBlending` | 0x8000 | `GL_BLEND` |

**Depth compare** (`TCompFunc`): `EGreaterEqual`=1, `ELessEqual`=2,
`EGreater`=3, `ELess`=4, `EEqual`=5, `ENotEqual`=6.

**Mix** (`TMixFunc`): `EModulate`=0, `EModulate2x`=1, `EAdd`=2, `ECustom`=3.

**Blend factors** (`TBlendFactor`): `EZero`=0, `EAlpha25`=64, `EAlpha50`=128,
`EAlpha75`=196, `EOne`=256, `ESrcColor`=257, `EOneMinusSrcColor`=258,
`EDstColor`=257, `EOneMinusDstColor`=258.

## Public API

242 exported symbols; the shape is:

* state: `SetTexture`, `SetTexturePower2`, `SetTextureCLUT`,
  `GetRenderState`/`SetRenderState`, `SetDepthFunc`/`GetDepthFunc`,
  `SetMixFunc`/`GetMixFunc`, `SetCustomMixTable`, `SetBlendFunc`,
  `SetCurrentColor`/`GetCurrentColor`
* frame: `Clear`, `Flip` (to a `CFbsBitGc` or `CDirectScreenAccess`),
  `BeginScene`/`EndScene`, `Bitmap`/`Device`/`Gc`/`Size`/
  `BackBufferAddress`/`DepthBufferAddress`
* draw: `DrawTriangleList` plus the large family of
  `DrawTriangleList` / `DrawTriangleListZ` / `DrawTriangleTextureList` /
  `DrawTriangleTextureListZ` / `DrawBilinearTextureTriangle` /
  `DrawBilinearTextureCKTriangle` variants, each with suffixes for the
  depth mode (`ZNE`, `ZEQ`, `ZLS`, `ZGR`, `ZLE`, `ZGE`), dither (`_Dither`),
  blend (`_Blend`) and white-light-texture (`_WHT`) permutations
* statistics: `ClearTriangleCounter`, `ClearDrawingCounter`,
  `ClearPixelCounter`, `GetTriangleCounter`, `GetDrawingCounter`,
  `GetPixelCounter`

The full mangled list is in `build/reference/nrenderer_api.txt`.

## The layer underneath: N3D = OpenGL ES 1.0

`libGLES_CM_NoE.lib` exports the N-Gage N3D surface, and it is plain
**OpenGL ES 1.0** — `glAlphaFunc`, `glBindTexture`, `glBlendFunc`,
`glDepthFunc`, `glDrawArrays`, `glTexParameter*`, … 158 symbols in
`build/reference/gles_cm_api.txt`. EKA2L1 implements the same API in
`src/emu/dispatch/src/libraries/gles1/gles1.cpp`.

So the graphics organ is: *a fixed-function software rasterizer on top of
GLES 1.0*. Replacing it with GLES 3.0 / GL 3.3 is a direct mapping of the
state table above.

## What this means for the port

The renderer organ is now fully specified without any ROM:

1. the state enums give the exact GL state to set,
2. the draw families give the vertex formats to emit,
3. `BeginScene`/`Flip` show the frame is rendered to an offscreen buffer and
   blitted — which is exactly the "internal resolution + upscale" model the
   modern build wants, so upscaling falls out naturally.

---

## Generation comparison (verified against the shipped binaries)

| | N-Gage 1.0 SDK (6.1 / Symbian OS 6.1) | The game (N-Gage 2.0 QD / Symbian OS 7.0) |
| --- | --- | --- |
| Renderer class | `CNRenderer` | `CNRendererE` (RTTI in `NRenderer16_2000afc0.dll`) |
| Calling convention | concrete class, **no vtable**, 242 methods exported and called by ordinal | **82 virtual methods** behind a vtable, only 3 exports |
| Platform C library | none (no Open C in Symbian 6.1) | `libc`, `libm`, `libstdcpp`, `libpthread`, `libz` |
| N-Gage engine | — | `runtime.dll` / `ngiutil.dll` / `ArenaEnv.dll` (UIDs `0x20001xxx`) |

So the 2.0 generation **refactored the renderer's calling convention**
(concrete + ordinal exports → virtual through a vtable) and added methods;
the class identity and the state model are the same.

### Evidence the state enum survived unchanged

Searching `NRenderer16_2000afc0.dll` for the SDK's render-state values as
32-bit literal-pool words:

| Flag | Value | Found |
| --- | --- | --- |
| `EAlphaBlending` | 0x8000 | ✔ |
| `EDithering` | 0x4000 | ✔ |
| `ESmooth` | 0x2000 | ✔ |
| `ELighting` | 0x1000 | ✔ |
| `ETextureLocal` | 0x0800 | ✔ |
| `EDoubleSide` | 0x0400 | ✔ |
| `ETexturePerspective` | 0x0100 | ✔ |
| `ETextureMagBilinear` | 0x0080 | ✔ |
| `ETextureColorKey` | 0x0020 | ✔ |
| `ETextureEnable` | 0x0010 | ✔ |
| `EColorWrite` | 0x0004 | ✔ |
| `EDepthWrite` | 0x0002 | ✔ |
| `ETextureMinBilinear` | 0x0040 | not present |

Blend factors also match: `EOne`=256, `EOneMinusSrcColor`=258 and
`EAlpha50`=128 all appear.

`ETextureMinBilinear` (0x0040) is absent, which is consistent with the 2.0
generation folding minification filtering into a single bilinear mode.

### What the SDK still does not give

The exact **order of the 82 vtable slots** in the 2.0 renderer, and any
methods added since 1.0. Both are recovered by decompiling
`NRenderer16_2000afc0.dll` and matching each slot's behaviour against the
1.0 API in `build/reference/nrenderer_api.txt`.

---

## Correction: "Arena" is the online service, not the 3D engine

The N-Gage SDK documentation (archive.org, `Ngage Arena.iso`, March 2004)
shows **N-Gage Arena** is Nokia's *online multiplayer platform* — acquired
from Sega.com, built on Sega's SNAP technology. Its feature set is:
network multiplayer gameplay, registration/login, chat rooms, one-on-one
chat, friends list/presence, rankings, player profiles, tournaments, message
boards, online content.

So `ArenaEnv.dll` is the **online client**, not a rendering engine. That
matters for the port: the Arena subsystem is exactly the online
functionality being stripped, so it is *deleted*, not reimplemented.

The game confirms it: it carries an `ArenaObserver` class (8 virtual
slots) whose methods take the Arena's own observer interface.

The graphics path is separate:

```
game logic  ->  game-side renderer abstraction
             ->  NRenderer16_2000afc0.dll  (in the game package, 594 fns)
             ->  N3D / libGLES_CM  =  OpenGL ES 1.0
```
