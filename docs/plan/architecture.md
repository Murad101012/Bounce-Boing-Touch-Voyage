# Architecture

## Target

Run the original game logic natively on Linux and Android without a CPU JIT:
the game's ARM machine code is translated ahead of time into C, compiled by
the host toolchain, and linked with a runtime that supplies the platform and
the frame presentation.

The design keeps three things separate:

1. **Guest code** — the original ARM instructions, lifted to C.
2. **Guest data layout** — the original 32-bit addresses, vtables, literals and
   absolute pointers.
3. **Host platform** — Symbian/N-Gage HLE, SDL3, rendering, audio, input,
   filesystem and Android integration.

This separation is what makes the port debuggable: a wrong result can be
classified as a lift bug, an HLE bug, or a host platform bug.

## Module map

| Shipped module | Size | Functions | Decision | Reason |
| --- | ---: | ---: | --- | --- |
| `Bounce3D.exe` | 985,692 | 2,057 | **recompile** | the game |
| `NRenderer16_2000afc0.dll` | 558,496 | 594 | **recompile** | Nokia's software renderer; N3D is inside it |
| `BBVdl.dll` | 3,328 | 35 | **recompile** | small game helper |
| `ngifilemanagerfactory_2000afc0.dll` | 783,120 | 459 | **HLE first pass** | file I/O; drags in Symbian `efsrv`/`euser` |
| `BounceBVCrack.dll` | 11,480 | 157 | **strip** | DRM/licence check; not needed |
| `AS_2000AFC0.exe` | 10,436 | 120 | **ignore** | installer stub |
| `runtime.dll`, `ngiutil.dll`, `ArenaEnv.dll` | small | — | **HLE** | math/platform helpers |
| `libc`, `libm`, `libpthread`, `libstdcpp`, `libz`, `euser`, `efsrv` | ROM | — | **HLE** | OS/runtime services |
| `drtaeabi`, `dfpaeabi`, `drtrvct2_2` | ROM | — | **HLE** | ARM C++/EABI helpers |
| `scppnwdl` | ROM | — | **HLE** | S60 pixel layer; only 3 ordinals used |

The module decisions are deliberately conservative. Recompiling a module is
preferred when it is game-owned and small enough; HLE is preferred when the
module is mostly an OS adaptation layer. `ngifilemanagerfactory` can be
recompiled later if its HLE proves too lossy.

## Why the original addresses stay

The E32 image contains absolute pointers in data and code: vtables, RTTI,
literal pools, function-pointer tables and the game's own resource structures.
Relocating all of them is possible but adds a second source of bugs.

Instead, the runtime gives the guest a 32-bit address space and maps guest
pages to host memory:

```
guest address 0x00008000  ->  code image bytes
guest address 0x00400000  ->  data image bytes
guest heap/stack          ->  host-allocated pages mapped at guest addresses
unmapped/MMIO             ->  host callbacks
```

Generated C never dereferences a guest pointer directly. Loads and stores go
through page tables or helpers. Guest pointer values therefore remain exactly
what the original program wrote, which keeps vtables and the asset loader
working without relocation.

This also solves the low-address problem: Linux `mmap_min_addr` and Android
will not map host memory at `0x8000` or `0x400000`, but the page table only
needs those as *guest* keys. The host pages can live anywhere.

### Memory model

- One 4 KiB page table for reads and one for writes, each indexed by guest
  address `>> 12`. Adopt the `3dsrecomp` layout: 2^20 entries per table,
  non-null entries point directly at host page bytes, null entries go through
  host callbacks.
- Image pages are read-only for code; data pages are read/write.
- Heap and stack are host allocations registered in the page tables at guest
  addresses.
- Unmapped pages fault through the host callback. The callback reports the
  guest PC, address, width and access type, then aborts with a useful trace.
- Host-visible pages (framebuffer, watched buffers, I/O) stay null in the page
  table so the host sees every access.
- Writes to code pages are recorded. Self-modifying code is not expected; if it
  appears, it is routed to the interpreter fallback and logged.
- All accesses are little-endian. Unaligned accesses follow ARMv6 rules; the
  emitter calls helpers where the host would fault.

### Image loading

The runtime loads the E32 image (or the ELF produced by `e32toelf.py`) into
the page table and applies the data relocations. Code bytes are kept for
hashing/verification and for the interpreter fallback; the generated C is the
normal execution path.

The loader also builds:

- the guest stack and initial `sp`;
- the BSS region;
- the import address table pages;
- vtable/function-pointer pages, which contain guest addresses and therefore
  need no relocation;
- TLS blocks for each guest thread.

## CPU and ABI

Adopt the `3dsrecomp` `Context`/`Host` interface (MIT) unless the P1 spike
shows a blocker.

```c
typedef struct Context {
    uint32_t r[16];          /* r15 is the next instruction address */
    uint8_t n, z, c, v, q, thumb, ge;
    int32_t budget;
    uint32_t exit, svc, depth, tls;
    uint8_t *const *read_pages;
    uint8_t *const *write_pages;
    uint32_t *vfp;
    uint32_t *fpscr;
    const Host *host;
    void *user;
} Context;

typedef void (*Code)(Context *);
```

Key choices:

- **State is passed explicitly.** Generated functions are `void fn(Context *)`.
  Direct calls are ordinary C calls with the same context. This avoids relying
  on the host ABI to match ARM AAPCS and makes guest threads independent.
- **`r[15]` is the next instruction address**, not `pc + 8`. The emitter
  computes ARM PC-relative values explicitly. This matches `3dsrecomp` and
  makes dispatch and exception resumes unambiguous.
- **Flags are separate bytes.** Conditional execution reads `n/z/c/v`; the
  emitter uses helpers for add/sub/shift flag semantics.
- **VFP is present but optional.** The game itself has no floating-point
  instructions; `NRenderer16` and the C++ runtime may. Keep the `vfp`/`fpscr`
  fields so VFP instructions can be lifted or interpreted.
- **`svc` exits to the host.** `exit = EXIT_SVC`, `svc` holds the number, and
  `r[15]` is the instruction after the `svc`. HLE decides what to do.
- **Budgeted execution.** The runtime runs a bounded number of instructions per
  entry, then returns to the host. This prevents a guest spin from locking the
  UI thread and gives the host a chance to pump events, present frames, and
  schedule other guest threads.
- **Interpreter fallback.** Any instruction the lifter cannot emit calls the
  host `interpret` callback for one instruction. This is a development and
  coverage tool; release builds should have zero fallback on reachable paths.

## Control flow and dispatch

Three kinds of control transfer:

1. **Direct branch/call to a known guest address** — emit a C call to the
   generated function. The caller sets the return address in `r[14]` and the
   callee returns normally.
2. **Indirect branch/call** — `host->lookup(ctx, address | thumb)` returns the
   generated entry, or null. The runtime then either interprets the target or
   aborts with a trace. This covers vtables, function pointers from data and
   `blx rN`.
3. **Return** — normal C return. The generated function restores `r[15]` from
   `r[14]` (or from the stack for `pop {..., pc}`) and returns to its caller.

A generated function may contain multiple entry labels (basic blocks). The
function compares `r[15]` with its start and jumps to the internal label when
entered by the dispatcher or after an exception. This is how `3dsrecomp` makes
entry points cheap while still supporting resume-after-`svc`.

The dispatch table is keyed by guest address with the Thumb bit preserved.
Function-pointer tables in guest memory contain guest addresses, so they need
no relocation: `lookup` resolves them at call time.

## Imports and HLE

The E32 import table gives a precise list of every outside function. For each
IAT slot:

- Assign a guest-visible stub address in a dedicated page.
- Fill the IAT slot with that stub address so original indirect calls work.
- Register the stub in the dispatch table with an HLE callback.
- Where the call target is statically known (a direct `bl` through a literal
  IAT slot), optionally rewrite it to a direct C HLE call during lifting.

HLE callbacks read arguments from `ctx->r[0..3]` and the guest stack, write the
result to `r[0]`/`r[1]`, and return. They never assume the host C ABI matches
ARM AAPCS.

### HLE layers

| Layer | Examples | Implementation |
| --- | --- | --- |
| ARM C++ runtime | `__aeabi_*`, `__cxa_*` | host helpers with ARM semantics; the published EABI list |
| Symbian libc/libm | `malloc`, `memcpy`, `printf`, `sin`, `pow` | host libc, with guest pointers translated |
| POSIX/pthreads | mutexes, semaphores, thread creation | host pthreads and a guest-thread table |
| Symbian `euser` | `RThread`, `RHeap`, `RFs`, descriptors, timing | custom HLE; semantics from existing organs and EKA2L1 reference |
| `libstdcpp` | iostream/string internals | thin host wrappers; only 7 ordinals used |
| `efsrv` | file server | direct host filesystem mapping |
| N-Gage platform | `runtime`, `ngiutil`, `ArenaEnv` | existing math semantics from `src/nga`/`src/organs` |
| `ngifilemanagerfactory` | file manager | host filesystem; original game paths mapped to asset dir |
| `scppnwdl` | 3 pixel-layer calls | host framebuffer/present, see `graphics.md` |
| audio | N-Gage audio manager | SDL3 audio/miniaudio behind original calls |

The manual port's `src/organs/` already contains working semantics for many of
these. Reuse the *logic* and constants; re-wrap the interface in ARM-ABI HLE
callbacks rather than the decompiled-C conventions.

## Threads and timing

The original creates at least a loader thread and an app/UI thread. The
runtime therefore needs:

- a guest-thread table with one `Context` and guest stack per thread;
- TLS indexed by guest thread id;
- host mutex/condvar/semaphore HLE;
- cooperative scheduling at budget boundaries and blocking calls;
- a monotonic guest clock and sleep HLE;
- a main host thread that pumps SDL events and presents frames.

The first milestone can run the loader thread to completion, then the app
thread. True concurrency is added only when the game needs it. Deterministic
single-thread scheduling is easier to debug and is sufficient for the loader.

Timing rule: keep the original 30 Hz simulation. The renderer may present at
display rate later, but gameplay ticks stay at the original cadence. The
manual port's finding that the frame interval is 33,332 µs is the reference.

## Host platform

- **Windowing/presentation:** SDL3 on Linux and Android. It is installed here
  (3.4.18) and matches the LAS/BOTW Android direction. The existing SDL2 host
  remains as reference.
- **Framebuffer:** the renderer produces 176×208 RGB565. Present through an
  SDL texture; integer scaling by default, linear scaling optional.
- **Input:** SDL keyboard/gamepad events translated into the game's N-Gage key
  state array; touch overlay on Android later.
- **Audio:** SDL3 audio or miniaudio behind the game's audio manager HLE.
- **Files:** game assets read from `build/sis-game` on desktop; Android asset
  or copied data directory later.
- **Settings:** simple INI/JSON next to the executable or in the platform data
  directory.
- **Android:** same runtime C compiled with the NDK; SDL3 activity; no JIT and
  no per-device generated code at runtime is required, though generated C may
  be built per ABI during development.

## Generated code shape

For each guest function, emit something like:

```c
RECOMP_EXPORT void fn_0004e37c(Context *ctx) {
    if (ctx->r[15] == 0x0004e37c) goto L_0004e37c;
    if (ctx->r[15] == 0x0004e390) goto L_0004e390;
    /* ... */
L_0004e37c:
    /* lifted instructions */
}
```

- Keep the guest address in the symbol name so traces map back to the binary.
- Do not hand-edit generated files.
- Shard ~100–200 functions per translation unit to keep compiler memory and
  link time sane.
- Emit one manifest with function address, mode, size, source file, and the
  imports/vtables it references.
- Generated files go under `build/`, never `src/`.

## What is not recompiled

The original system libraries are not shipped and are not recompiled. Their
semantics are either published (ARM EABI, POSIX, C library) or recovered from
the existing organs and EKA2L1. The online/DRM modules are deliberately
dropped.

## Acceptance for the architecture

The architecture is accepted when:

- a real game function can be lifted, compiled, called from a host harness and
  verified against an interpreter;
- a guest pointer/vtable round-trips through memory and dispatch without
  relocation;
- an HLE import can read ARM arguments and return a value;
- the runtime can run a bounded guest loop without hanging the host.
