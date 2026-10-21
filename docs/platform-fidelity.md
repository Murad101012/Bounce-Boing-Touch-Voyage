# Platform fidelity reference

Facts needed to make the port behave *identically* to the original, while
adding modern features. Sources: the N-Gage SDK 6.1 (`github.com/ngagesdk/sdk`),
the `3dtypes` and `N-Vision` repositories in the same organisation, and the
N-Gage Arena SDK documentation.

## Display

From `N-Vision/firmware/src/ngage.h`:

```c
#define NGAGE_DISPLAY_WIDTH  176
#define NGAGE_DISPLAY_HEIGHT 208
extern char display_buffer_rgb565[];
```

* Native framebuffer: **176 × 208, RGB565**, little-endian.
* The N-Gage wrote raw channel values in the range **0–240**, not 0–255.
  Reproducing that keeps colours identical to the original rather than
  slightly washed out.
* The framebuffer is a plain linear array, so the original game blits into
  it directly — the same model works for an offscreen render target at any
  multiple of 176×208.

## Numeric conventions

The N-Gage's 3D math is **16.16 fixed point** (`3dtypes.h`):

```c
typedef int TFixed;
#define KFixOne 0x10000
#define Int2Fix(i) ((i) << 16)
#define Fix2Int(i) ((((unsigned int)(i) > 0xFFFF0000) ? 0 : ((i) >> 16)))
#define Real2Fix(i) ((TFixed)((i) * 65536.0))
```

* `TFixed` — 16.16 signed fixed point, one unit = 1/65536.
* `FixMul` / `FixDiv` — 64-bit intermediate multiply, then >>16 with carry.
* `FixSqrt`, `FixSinCos(int Angle, int &Sin, int &Cos)` — angle is a raw
  integer, not radians.
* `TPoint3D` (`iX`, `iY`, `iZ`), `TVector`, `TMatrix` with
  `RotationX/Y/Z`, `RotationAxis`, `Scale`, plus `Normalize`/`Length`.

Symbian's own `e32math.h` is present in the SDK for the same conventions.

**Porting consequence:** reproduce the game's arithmetic in fixed point
(or convert to float with identical rounding). A float port that "looks
the same" can drift by a pixel per frame in the physics, which shows up as
different bounce behaviour — the classic way a port stops being identical.

## Timing

The original ran a fixed-rate simulation on a 104 MHz ARM7 and presented to
a small panel. The port must run the **simulation** at the original tick
rate and only the **renderer** at display rate, or the game speeds up on
a 144 Hz monitor. The exact tick rate is read from the game's own frame
counter (derivable from the decompiled code) rather than assumed.

## The renderer

* `docs/formats/nrenderer.md` — class, member layout, render-state and
  depth/mix/blend enums with exact values, 242 exported API symbols.
* The N3D layer beneath is **OpenGL ES 1.0** (`libGLES_CM`).
* The game's copy is the next generation: `NRenderer16_2000afc0.dll`, class
  `CNRendererE`, **82 virtual methods** behind a vtable.

## What is *not* needed for fidelity

The **Arena** subsystem is the online multiplayer platform (accounts, chat,
rankings, tournaments). It is stripped, so `ArenaEnv.dll` and the game's
`ArenaObserver` need no replacement — only a stub so the rest of the game
links.

## Source material

| Source | Use |
| --- | --- |
| `github.com/ngagesdk/sdk` | SDK 6.1: renderer class, 3D math, import libraries, headers |
| `github.com/ngagesdk/3dtypes` | fixed-point 3D maths |
| `github.com/ngagesdk/N-Vision` | display geometry and pixel format |
| `github.com/ngagesdk/ccleste`, `wordle`, `kagekero`, `open8` | completed portable N-Gage ports — structural templates |
| `github.com/ngagesdk/n-gine` | portable engine for new N-Gage games |
| `github.com/ngagesdk/tools` | asset packers |
| archive.org `nokia_sdks_n_dev_tools2` | N-Gage Arena SDK documentation, Symbian 2nd Ed SDK |
