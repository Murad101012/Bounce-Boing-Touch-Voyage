# Graphics plan

## The key finding

`NRenderer16_2000afc0.dll` is the game's shipped renderer (class
`CNRendererE`, 594 functions). It is a **software rasterizer** with a 16-bit
back buffer and a 16-bit depth buffer.

Its E32 import table is tiny:

```
drtaeabi{000a0000}.dll   4 functions  [135, 158, 184, 524411]
scppnwdl{000a0000}.dll   3 functions  [3, 5, 7]
```

There is **no `libGLES_CM` import in the shipped renderer**. The N3D/GLES 1.0
surface described by the old SDK is the 1.0 generation's public API; the 2.0
renderer carries its N3D implementation internally and only calls the S60
pixel layer to present/blit. The earlier manual plan's assumption that the
port must reimplement a GLES 1.0 boundary is therefore not the shortest path.

Implication: **recompile `NRenderer16` and HLE only its three `scppnwdl`
calls.** This preserves Nokia's rasterizer, texture formats, depth tests,
blending, lighting and dithering exactly, and reduces the graphics bring-up
from “reimplement N3D” to “find and implement three pixel-layer ordinals”.

## Frame path

```
Bounce3D.exe
  -> game scene/camera
  -> NRenderer16 (recompiled software rasterizer)
       -> RGB565 back buffer + 16-bit depth buffer
       -> scppnwdl ord3 / ord5 / ord7 (HLE)
            -> host RGB565 surface
            -> SDL3 texture
            -> integer or linear upscale to window
```

The original native size is 176×208 RGB565, the N-Gage QD panel. The game's
own blitters produce 16-bit pixels. The host presents that surface; it does
not change the simulation resolution in the first milestone.

## What to reverse about `scppnwdl`

The three ordinals are currently decompiled as empty stubs, so their signatures
must come from the call sites in `NRenderer16` (and the two calls in
`ngifilemanagerfactory`).

Investigation tasks:

1. Locate every call site of the three IAT slots in `NRenderer16` and
   `ngifilemanagerfactory`.
2. Read the ARM around each call to recover the argument registers, return
   value and object layout.
3. Identify whether the arguments are raw pixel pointers, `CFbsBitmap`-like
   objects, `CFbsBitGc`/`CDirectScreenAccess` objects, or a descriptor.
4. Identify the pixel format, stride, origin, clipping and whether the call
   presents, copies, or only configures.
5. Write an HLE that maps the guest operation onto a host RGB565 buffer and a
   present operation.
6. Compare a captured frame against EKA2L1 or a reference screenshot.

Known likely meanings to test, not assume:

- `ord3` / `ord7` appear in both the renderer and the file manager, so they may
  be shared pixel/screen helpers rather than a single “flip”.
- `ord5` appears in the renderer only.
- The renderer's `Flip` API takes either a `CFbsBitGc` or a
  `CDirectScreenAccess`; the HLE may need to model one of those objects enough
  for the renderer to write its back buffer through it.

The existing `docs/formats/nrenderer.md` has the class layout, render-state
values and the 82 virtual-method map. Use it to identify the `Flip` path and
the back-buffer address.

## Renderer recompilation details

- Recompile all 594 functions; do not stop at the 82 virtual methods. The
  renderer's internal draw pipelines are function-pointer tables selected by
  render state.
- The renderer's vtables and function-pointer tables contain absolute guest
  addresses. The guest-address page-table design means they need no
  relocation; dispatch resolves them.
- The renderer's data/BSS must be loaded and mapped alongside the game.
- It imports four ARM EABI helpers; HLE those first.
- It has three exports; map them to the loader's expected names/ordinals.
- It may call back into game code through function pointers; the shared
  dispatch table handles that.

## Presentation

### P4 — exact presentation

- Guest framebuffer: 176×208 RGB565.
- Host: SDL3 window, streaming texture, nearest-neighbor integer scale by
  default.
- Modes: integer scale, fit/linear, 1×, 2×, 3×, 4×, fullscreen.
- Aspect: original 176:208 letterboxed; stretch optional.
- Frame pacing: 30 Hz simulation, present the latest completed frame.
- No widescreen or internal-resolution change yet.

This is the first visible milestone and the acceptance evidence for P4.

### P8 — modern features

These are deliberately later because they change the renderer/game view, not
just presentation.

- **Upscaling:** already covered by the host texture filter. Integer and
  linear modes are cheap.
- **Internal resolution:** the renderer's back buffer is 176×208. Raising it
  requires either a renderer patch (allocate a larger back buffer and adjust
  its `iSize`, viewport, depth buffer and projection) or replacing N3D with a
  modern renderer. Test whether `BeginScene`/`iSize` can be driven at 2×/3×
  without breaking the game's clipping and 2D UI. Do not promise this until
  measured.
- **Widescreen:** requires a wider projection/FOV or extra horizontal view.
  The game's camera logic and 2D UI assume 176×208. This is a game-specific
  patch, not a presentation toggle. The LAS/BOTW widescreen work is the
  reference for the approach, not reusable code.
- **Anti-aliasing:** if internal resolution can be raised, MSAA/SSAA may be
  possible; otherwise a post-process SMAA/FXAA pass on the presented image is
  the fallback. The original pixel-art look must remain the default.
- **High refresh:** simulation stays at 30 Hz. Presentation can run at display
  rate by repeating the latest frame; interpolation would require renderer
  state capture and is not a first-pass goal.
- **Modern renderer (optional):** if the software renderer becomes a CPU
  bottleneck at higher internal resolution, HLE the N3D draw calls and emit
  OpenGL/GLES draws. This is the LAS/BOTW-style renderer replacement. It is a
  larger project and should be considered only after the original renderer
  path is playable.

## Fidelity checks

- Native framebuffer hash for a deterministic frame.
- Screenshot comparison against EKA2L1 running the same build (when available).
- Check that the renderer's `Clear`, `BeginScene`, `EndScene` and `Flip` paths
  are reached in the same order as the original.
- Watch for missing `scppnwdl` calls: a frame that never presents, a black
  surface, or a stale frame is usually an HLE signature/ordering bug, not a
  lift bug.
- Validate RGB565 channel order and the N-Gage 0–240 channel range documented
  in `docs/platform-fidelity.md`.

## Graphics risks

- The three `scppnwdl` functions may be more than a blit: they may allocate or
  configure screen access objects. The HLE must model enough of the object
  lifetime.
- The renderer may rely on S60 bitmap/device/gc objects allocated elsewhere.
  If those objects are created by `ngifilemanagerfactory` or game code, their
  layouts must be preserved or HLE'd consistently.
- The software renderer may be slower than expected on Android at 176×208,
  but the resolution is tiny; this is unlikely to be the first bottleneck.
- Widescreen/internal resolution may expose assumptions in the game's camera
  and UI code. Keep those features opt-in.
