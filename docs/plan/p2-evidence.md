# P2 progress — boot-path lift

Date: 2026-10-30; updated 2026-11-07

Status: **in progress**. The pipeline discovers Thumb functions, the
`FUN_0004e910` boot-thread path matches the interpreter, and the boot thread
now passes the `FUN_BC7A8`/`__ARM_switch8` check. The current run reaches the
loading-screen frame loop; the next blocker is the loading/renderer state and
a real window/focus event path.

## Reproduce

```sh
SEED_FILE=build/extra-seeds.txt SCAN_THUMB=1 tools/armlift/build.sh
```

This regenerates with Thumb gap scanning, compiles every generated C file,
links the harness, and runs the P1 differential checks. It is slower than the
default P1 build because it emits the larger function set.

## Discovery

```text
image: code 0x00008000+0xED87C, data 0x00400000+0x1F4, bss 0x4C,
       entry 0x00008000, 365 imports
discovery: 4143 functions (4143 generated), 841436 code bytes (86.5%),
           10694 literal bytes, 3330 indirect, 8 svc, 83 gaps
```

The previous 81.8% result only followed ARM leads. `--scan-thumb` adds guesses
for `push {..., lr}` halfwords in unknown runs; the donor decodes each guess and
rejects it when it does not look like code. This raises coverage to 85.8%
without increasing the true `svc` count above 8.

Largest remaining gaps:

| Start | Length | Likely contents |
| --- | --- | --- |
| `0xDD93C` | `0x160F0` | embedded data/strings, not code |
| `0xF3E30` | `0xE30` | data near the end of text |
| `0xF4D06` | `0xB76` | data near the end of text |
| `0xC2D10` | `0x5FA` | remaining Thumb code |
| `0x8A3B4` | `0x32C` | unknown |

`0x4E37C` and `0x4E910` are discovered as ARM functions with source `scan`.

## Boot trace

From `FUN_0004e910`, the first HLE call is `runtime_ord9` at `0x4E934`.
Registers, NZCV, 256 stack bytes and the 576-byte data+bss region match
Unicorn exactly:

```sh
tmp/unicorn-venv/bin/python tools/armlift/verify.py \
  --start 0x4e910 --stop-import 0
```

Result: `PASS`.

`FUN_0004e37c` expects a manager object in `r0`; the zero-initialized harness
faults reading manager `+0x84`. That is the next runtime construction step, not
a lifting failure.

## Seeding notes

Raw Ghidra `INDEX.tsv` addresses carry no ARM/Thumb mode. Seeding all of them as
ARM produced 4,996–25,000 false `svc` sites; the bytes were mostly Thumb code
and embedded data. `--seed-file` now accepts an explicit `arm` or `thumb` mode.
Even with modes, addresses at `0xEF000+` in this image are data tables and must
not be seeded. `--scan-thumb` is preferred for ordinary discovery because the
donor validates its guesses.

## 2026-11-07 — `__ARM_switch8` unblocked

`FUN_BC7A8` checks that `FUN_BCE3A` and `FUN_BCF74` both return `0x20`. Those
functions are compiler-generated dense-switch/state-machine code, not DRM.
Each switch calls the `drtrvct2_2` ordinal-28 veneer at `0xCC6BC`; the bytes
immediately after the call are the switch table, not instructions.

Table layout (confirmed on this image): at return address `ret`, byte `ret` is
the case count, byte `ret+1+i` is the byte offset for case `i`, byte
`ret+1+count` is the default offset, and the Thumb target is
`(ret+1 + offset*2) & ~1`. `0xBCE54` has 12 cases, first target `0xBCF60`;
`0xBCF8A` has 8 cases.

Changes:

* `tools/armlift/src/main.rs` finds the ordinal-28 veneer by matching the
  `ldr pc,[pc,#-4]` literal slot against the import table, then passes it to
  discovery.
* `discover.rs` treats a call to that veneer as terminal, marks the table bytes
  literal, and adds every case target as a label of the containing function.
* `harness.c` implements the helper: `count=byte[lr-1]`,
  `offset=byte[lr + min(index,count)]`, `target=lr+offset*2`, then sets
  `r15`/`thumb` from the target. Ordinal 28 returns without the normal
  `import_return`.

Result: `imports 0..10` still PASS; the boot run passes the previous
`0x0601E629` fault and reaches `LoadingScreenScene::vfunc_5`
(`0x3B130`). A 1B-instruction run now ends only on budget exhaustion inside the
loading-screen frame path, with `r5=0x20055480`, not on an unmapped access.
The current next step is the loading/renderer state (`DAT_00400058+0x3c0`
vtable slots `0x54/0x58/0x6c`) and real focus/window events.

## 2026-11-09 — loader tooling and `sprintf`

Added `tools/armlift/dev.sh` for incremental relink, loader assertions, trace
capture and the differential checks; `relink` recompiles only generated C files
whose timestamps changed. Added `tools/armlift/trace_diff.py` for a
first-divergence diff between harness event traces and
`tools/armlift/imports_contract.tsv` for the known import handlers.

`FUN_C108C` formats the six plugin method names with `sprintf("%d", index)`.
The harness did not emulate `libc_ord340`, so every `BBVdl_ord4` lookup saw an
empty name. `guest_sprintf` now supports `%d`, `%u`, `%x`, `%s`, `%c`, `%%`
and simple width/zero padding. The trace now resolves names `1..6` correctly;
`C108C` still returns `0x20`, but `BCE3A` remains `0x47` because the selected
renderer method returns the wrong contract value. Next: identify which
`BBVdl_ord4` method `BCE3A` calls and model its real return, then re-run
`tools/armlift/dev.sh check-loader`.

## 2026-11-21 — texture pipeline unblocked; first draw faults on null surface

`strip_validation.py` now makes the plugin-factory bypass permanent (no more
`STRIP_PLUGIN_INIT=1` env). Four import handlers were added to `harness.c`,
all "shape over label" except where noted:

* `libz_ord5` = strncmp (suffix checks via `FUN_0006558C`).
* `libc_ord350` = strcmp, not fprintf (format chain in `FUN_0006F484`;
  matches manual-port `thunk_EXT_FUN_0000015e`).
* `libc_ord401` = tolower (extension lowercase in `FUN_0006F484`).
* `libc_ord364` = strncmp (the slot the suffix checks actually call;
  unhandled it returned 0 = equal, so extension-less names skipped the
  `.ntx` rewrite and the format detector read "ait" from "portrait").
* `libc_ord348` = strchr-or-strcat by argument size (manual-port thunk
  `0x15c`; appends `.ntx` in `FUN_00065EF8`).
* `libpthread_ord21` shape-dispatched: allocator (small r0) vs
  pthread_create (r0 = handle, r2 = code); the loader spawns `FUN_0004E910`
  through the second shape, run synchronously.
* `libpthread_ord1` = free (no-op), `libpthread_ord12` = setstacksize
  (no-op, was miswired as malloc and exhausted the heap), plus a defensive
  `euser_ord613` pthread_create (unused; the real create is ord21's
  thread shape).

Result at 4M budget: 9 textures fully stream through the plugin file
callbacks (both splashscreens, finger icon, 4 borders, localization.bin,
`FONT_MENU_MEDIUM.ntx` with 70 reads), `vfunc6/load` runs, and the loading
screen reaches its first 2D draw: update `vfunc5` → resource slot 0
(`f_0004F6E8`) → `FUN_00039B28` → `FUN_0003D878` → blitter `FUN_0003D22C`,
which faults writing to `0x0`: the N3D_Context surface object
(`0x20029148`, vtable `0xF0C1C`, confirmed destructor prints
"N3D_Context deleted") has `+0x38` (pixel buffer) unset. The context init
(`FUN_00079F34`) only stores 240x320 from `backbuffer_info`; the pixel
buffer is expected from the NRenderer/window path that P4 owns.

Next: P3 draws first blood at P4's boundary. Either HLE a dummy 240x320x2
framebuffer into the N3D_Context `+0x38` slot (find the writer: likely an
NRenderer `+0x74` method or window-lock call currently mapped to
`CALL_NOOP`), or stub the blitter present path until P4 recompiles
`NRenderer16`. Do not widen the draw call; the fault address
(`pc=0x3D22C lr=0x3DDA8`) and surface dump reproduce it exactly.

## 2026-11-23 — surface bound, first draw executes, loader thread dies in .prs number parsing

GDB hardware watchpoints on the N3D_Context header (guest `0x20029148`,
watch set at `f_0007A154` entry) showed `+0x38` (pixels) is NEVER written
while `+0x30/+0x34` (dims) are first set correctly by `FUN_00079F34` then
CLOBBERED with the app pointer by `FUN_000BC43C` (called from the flush
`FUN_0007B0E8`). Root cause chain, all in the HLE window/backbuffer object
(`0x500001E0`), whose vtable slots were `CALL_NOOP`:

* backbuffer index 5 (`+0x14`): size query. `FUN_000BC520` calls it as
  `method(outptr, backbuffer)`; uninitialized stack flowed into the N3D
  dims. New `CALL_BACKBUFFER_GET_SIZE` writes 240/320.
* backbuffer index 6 (`+0x18`): pixel-format query. `FUN_000BC2F0`
  accepts `0x4010/0x8010/0x10010/0x40020`; a 0 took the failure path so the
  surface buffers were never allocated/bound. New
  `CALL_BACKBUFFER_GET_FORMAT` returns `0x10010` (matches config format).
* backbuffer index 8 (`+0x20`): pixel-pointer query. `FUN_000BC43C`
  stores the result in wrapper `+0x14`, copied to N3D_Context `+0x38` (the
  2D blit destination). New `CALL_BACKBUFFER_GET_PIXELS` returns one
  persistent 240x320x2 guest buffer; P4 replaces it with a presentable
  surface.

Result: the `0x3D22C` fault is gone; the first draw executes (121 blits
over 8 frames at 500M budget, no fault). vfunc6 flags verified set via
watchpoints (`f62/f63/f65/f66` = 1, all from `f_0003B8A4`←`f_0004E37C`).
But the loader thread (spawned at `0x4F1E8`, runs `FUN_0004E910`) dies
before the `+0x9b` gate: new `HLE_THREAD_TRACE` diagnostic in
`hle_call_guest` reports `guest-call fn=0x4E910 exit=3 (UNWIND)`, which the
old code swallowed silently while the main loop drew 500 frames of a
half-loaded game.

Thread-death chain (all inside loading `bounce.prs`, first of the five
particle files): `.prs` value parsing needs float/double helpers that were
unhandled, each fixed in order with the loader advancing each time:

* `libc_ord185` = isdigit (decomp thunk `0xB8`): digit scan in the double
  parser `FUN_000662E4` (`0x665CC`). Always-0 zeroed every parsed number.
* `libc_ord191` = isspace (thunk `0xBE`): comment stripper in
  `FUN_0006DA10` (`0x6DAC4`).
* `libc_ord402` = toupper: token normalizer in `FUN_00065C8C`
  (`0x65D0C`); empty tokens failed the type-table lookup in `FUN_00070A10`.
* `dfpaeabi_ord2/ord3` = unsigned-64 compares that RETURN APSR FLAGS
  (callers branch on C/Z with no intervening `cmp`; the lifter's
  per-call `SYNC_IN` already reloads flags, verified in `code016.c`).
  Used for +-DBL_MAX clamps in `FUN_000662E4`.
* `libpthread_ord12` is DUAL-SHAPE like ord21: malloc for small `r0`
  (the `.prs` line-buffer growth) vs setstacksize no-op when `r0` is a
  guest pointer (`>= 0x10000000`, the `0x4F1B0` attr path). A blanket
  no-op starved the parser.
* `0xD0ADC` (a real dtor reached only via vtable) added to
  `build/extra-seeds.txt` as `arm`; rebuild lifts it (4156 functions).

Every parse failure funnels into the same trap: an `Invalid ...` error is
formatted via `FUN_000671F4`→`FUN_00063680`, whose error branches call
`FUN_000671F4` again (the playbook's documented formatter recursion),
blowing past the 2048 depth limit → `EXIT_UNWIND` → swallowed thread
death. GDB `bt -30` at the exit write shows the full chain
(`vfunc6→1B6AC→7F330→8749C→87024→86860→...→671F4→63680→∞`).

Current frontier (repro: 2B budget, faults at `pc=0x64FCC lr=0xCF7CC`
reading `0xFFFFFFF8` inside the exception ctor): `SystemMaxEmissions`
still parses as 0, so `FUN_000859B0`'s first range check still throws.
Still-missing double-arith identities: `libm_ord4` (called at `0x66F3C`
with constant `(1.0, 0.0)`?), `dfpaeabi_ord7` (tail-called converter at
the end of `FUN_00067314`), `dfpaeabi_ord12`, `libm_ord122`. The
accumulator (`×10`) path in `FUN_000662E4` (`0x665F8` region, via
`libpthread_ord7`?/`libc_ord371`?) is the next read. Useful probes that
already exist: `HLE_THREAD_TRACE=1` (swallowed guest-call exits),
GDB watch on `ctx+76` (the exit field) with `bt -30`, lr-conditioned
breaks on `f_000671F4` per error site (e.g. `0x85A78` = first 859B0
check), string-pool reads via `guest_read32` in GDB python.

## 2026-11-23 — first visual: N-Gage splash PNG dump (dev-only)

`NGA_DUMP_FB=N` dumps `tmp/fb-N.png` on entry to blit #N;
`NGA_DUMP_END=1` dumps `tmp/fb-9999.png` at run end. Dependency-free
stored-deflate PNG writer, RGB565→RGB888, gated so normal runs are
unaffected; not part of the shipped port. First capture (4M budget,
torn at ~3/4 height by budget expiry): the authentic N-Gage splash —
white patterned background with the orange/blue N-Gage logo, correct
colors. Proves the NTX decode, 2D blitter, dims, stride, and surface
binding end to end. Tick-based capture was too early (ticks run ahead
of the first draw); blit-count and end-of-run triggers work.

`NGA_DUMP_SEQ=N` dumps every Nth vfunc4 tick to `tmp/fb-seq/fb-%05d.png`
(N=6 is 0.2s of game time at 33.3ms/tick). Two hard limits found while
capturing: (1) each frame's software blits cost ~2M guest instructions,
so a 2.1B budget caps a single run at a few hundred ticks; (2) budgets
above ~9M let the loader thread reach its known `.prs` error path and
fault, while small budgets cut the thread early (exit swallowed) and the
main loop keeps drawing the loading screen. Net: per-run captures cover
the boot + early loading screen only; full 1-2 minute captures have to
wait for the loader gate. Wall-clock time() is now pinned
(`NGA_FIXED_TIME`, default fixed) after runs diverged on it — required
for reproducible debugging; restore a real clock with boot offset in P4.

## 2026-11-23 — .prs integer tail fixed, first Loading capture, stall found

- Slot table beats labels: raw slot bytes show `0xCC558=dfpaeabi#8`
  (not 41) and `0xCC5F8=drtaeabi#191` (not dfpaeabi#8). Trust raw slots.
- `FUN_0006E354` is a double→int round-trip check: `ord8=d2iz`,
  `ord41=i2d`, `ord1=dcmpeq` (Z iff equal), `moveq` takes the int.
  Verified live: 30.0→30, 1000.0→1000. The error-path "throw" is
  drtaeabi_ord191 (still unhandled/no-op), never dfpaeabi_ord8.
- `libm_ord122=pow` (exponent scaling, always exp=0.0 in the .prs set),
  `libm_ord4=fabs` (NEG path returns `-fabs(magnitude)`; all observed
  calls pass 1.0, i.e. the four `CONSTANT -1` fields).
- Harness now refills an exhausted budget and re-dispatches from r15
  (`NGA_BUDGET_ROUNDS`, guest stack holds the return chain), because one
  INT32_MAX round (~1250 ticks) cannot cover loading. 8 rounds ≈ 17B
  guest insns ≈ 654 frames; 16 rounds ≈ 34B ≈ 1283 frames.
- Visual proof: splash → PEGI 3+ → Loading screen with advancing bar,
  saved under `tmp/fb-seq/` (0.2 s spacing). Loader opens 40 files
  (splashes, fonts, localization, load_*, icons, menu_*, bounce.prs,
  particle_bounce.ntx) then goes silent while vfunc4 keeps drawing
  Loading: with the synchronous pthread model, `hle_call_guest`
  restores exit/budget and swallows a mid-loader budget exhaustion, so
  the main thread spins on the gate. Next: resumable guest calls
  (or per-tick loader slices) instead of wider budgets.
- Temp, env-gated only: `HLE_LIBM_TRACE` in harness.c.

## 2026-11-23 — loader completes: ord6 compare, nanosleep pump, gate +0x9b=1

- Root cause of the two failing check-id validations (expected `0xF14E4`/
  marker 4, reader returned file bytes): the `.hgr` camera-chunk loop
  exited after 1 of 2 cameras, so the tag read landed mid-chunk on
  `Camera02`'s name (`00 08 43 61`). The loop exits early because
  `dfpaeabi_ord6` at `8E510` left C clear (our HLE was a no-op `r0=0`):
  C=0 falls through, clobbers the loop counter with a `63E1C` pointer,
  and the bound check fails. Device-correct behavior needs C=1 there.
- `dfpaeabi_ord6` is the reversed-operand sibling of ord5
  (C=(r1>=r0)): the 8E510 site needs C=1 for field>=lower-bound, and
  1282/1377 observed ord6 sites are `(x, 0)` zero-checks, meaningless
  under a forward reading (always true). ord5 stays forward
  (8CBAC scene check + 83C90 min/max evidence unchanged).
- All 10 `.hgr` chunk tags now verify (`00`–`09`, 0 mismatches) and tag
  `04` reads at file offset 26772 as authored.
- Second stall was a single-threaded deadlock, not missing data: the
  worker's `3B8A4` spin-waits (`nanosleep`, libc_248) for scene+0x61==0,
  which only vfunc4 clears at state 6, but vfunc4 ticks only on the main
  thread, which is blocked inside the synchronous nested worker call.
  Fix: `libc_248` pumps the loading scene's vfunc4 (bounded; `hle_call_guest`
  saves/restores regs) as a stand-in for the concurrent main thread, and
  nested `hle_call_guest` refills an exhausted budget (max 3) so the loader
  thread can finish instead of dying at INT32_MAX with the main spin unseen.
- `FUN_0004e37c` now runs all stages through `4E4A4` and the game reaches
  the main-loop wait at `0x30338`; no fault, deterministic end state
  (`hle=293757`, identical across runs and across the probe cleanup).
- Post-loading frames are black/static (61 identical dumps): nothing is
  drawn yet because drawing needs the main loop, which waits on the OS
  layer (events/vsync at `0x30328`–`0x30358`). That is P4 work.
- Contracts: `dfpaeabi_ord5` (forward) and `ord6` (reversed) plus
  `libc_248` (nanosleep + vfunc4 pump) rows appended to
  `tools/armlift/imports_contract.tsv`.
- All session TEMP probes removed (generated code + harness); kept only
  the ord6 handler, the 248 pump, nested refills, and the scene stash.
  Remaining known risk: `drtaeabi_ord191` (C++ throw) is still a no-op
  fallthrough — dormant (no throws observed since the tags pass).
