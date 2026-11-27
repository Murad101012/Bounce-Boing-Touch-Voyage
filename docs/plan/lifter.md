# Lifter and generated code

## Purpose

The lifter turns the shipped ARM/Thumb machine code into portable C. It is the
part that replaces both the decompiled-C scaffold and a CPU JIT.

It must be:

- **ahead of time** — no guest code is translated while the game runs;
- **reproducible** — same image + same tool version produces the same C;
- **inspectable** — every generated function carries its guest address;
- **verifiable** — each function can be compared against an interpreter;
- **incremental** — unsupported instructions fall through to an interpreter
  during bring-up instead of stopping the build.

## Primary donor: `3dsrecomp`

`fearkov/3dsrecomp` (MIT) is the closest existing tool:

- targets ARMv6K, the same family as the N-Gage 2.0 ARM11 devices;
- emits C for ARM, Thumb and VFP;
- uses a `Context`/`Host` ABI with page tables, dispatch, `svc` exits and a
  budget;
- has interpreter fallback for instructions it does not emit;
- verifies recompiled functions against Zakuro's interpreter, comparing
  registers, flags and memory;
- finds functions from entry points, calls, exports, relocations, pointers in
  data, and interpreter hints.

It is a 3DS frontend, not an E32 frontend. The plan is to reuse/adapt its
**code generator, ABI and verification model**, and write a new E32 input and
function-discovery layer.

### What to reuse

- `src/codegen/` — ARM/Thumb/VFP to C.
- `abi/recomp.h` — context, page tables, host callbacks, entries, budget.
- Verification harness shape (`verify.rs`) and the idea of per-function
  differential tests.
- Function hint loop: run, record interpreted addresses, feed them back as new
  seeds.

### What to replace

- 3DS ROM/NCCH/CRO parsing with E32 parsing.
- 3DS memory map and service assumptions with the N-Gage guest map and HLE.
- 3DS module discovery with E32 exports, imports, RTTI/vtables, Ghidra
  `INDEX.tsv` and data pointers.
- Zakuro-specific host runtime with our SDL3/HLE runtime.

### Fallback if adaptation stalls

If the `3dsrecomp` codegen cannot be separated from its 3DS assumptions within
the P1 time box, write a minimal ARMv6/Thumb lifter using the same ABI. Use
`gba-recomp` (JRickey, Apache-2.0) and `N64Recomp` (MIT) as architecture
references. Do not start a from-scratch lifter before the spike fails; the
donor is the main schedule accelerator.

## Inputs

The lifter consumes a normalized image description produced from the E32
binary:

```json
{
  "name": "Bounce3D",
  "entry": 0,
  "code_base": 32768,
  "code_size": 972924,
  "data_base": 4194304,
  "data_size": 500,
  "bss_size": 76,
  "cpu": "ARMv6",
  "sections": [{"name": "text", "guest": 32768, "file_offset": 156, "size": 972924}],
  "imports": [{"dll": "libc", "ordinal": 182, "iat": 4198400, "name": "malloc"}],
  "exports": [],
  "relocations": [],
  "functions": [{"address": 323196, "mode": "arm", "source": "ghidra"}],
  "vtables": [{"address": 106500, "class": "BounceApp", "slots": []}]
}
```

Sources for that description:

- `tools/e32parse.py` — header, imports, exports, sections, CPU.
- `tools/e32toelf.py` — ELF view and relocation/IAT metadata.
- `tools/rtti.py` / `build/elf/*.rtti.json` — classes, vtables, slot names.
- `build/decompiled/*/INDEX.tsv` — function boundaries and Ghidra names.
- `build/addrmap.tsv` — address-to-function containment.
- `docs/port-surface.md` — import surface and known ordinals.

The existing Python tools remain the source of truth for packaging and metadata.
The lifter must not depend on Ghidra's decompiled C.

## Pipeline

```
Bounce3D.exe
  -> E32 parse (Python)
  -> normalized image JSON + code/data bytes
  -> function discovery (Rust)
  -> ARM/Thumb decode + control-flow analysis
  -> basic blocks + labels
  -> per-instruction lift to C
  -> sharded C files + manifest
  -> host C compiler (clang/gcc)
  -> libgame.a / libgame.so
  -> link with runtime + HLE
```

Each stage writes a report under `build/recomp/`:

- `image.json` — normalized input;
- `functions.tsv` — address, mode, size, source, status;
- `coverage.json` — instructions lifted, interpreted, unsupported;
- `imports.json` — import slots and HLE binding status;
- `manifest.json` — generated source files and function ranges;
- `verify/` — differential test results.

## Function discovery

Seeds, in priority order:

1. E32 entry point and exported functions.
2. Direct `bl`/`b` targets from already-discovered code.
3. Function pointers in RTTI vtables (`*.rtti.json`).
4. Function pointers in data and literal pools that point into the code range.
5. Ghidra `INDEX.tsv` boundaries for this binary.
6. Import stubs and loader entry points.
7. Interpreter hints: every address the fallback interpreter executes but the
   lifter did not know starts a new function.

The result is a set of `(address, mode)` pairs. Mode is ARM or Thumb; the Thumb
bit is preserved in dispatch keys. A function can be entered at multiple labels
(basic blocks), especially after calls or `svc`; those become entries even if
they are not function starts.

### Discovery traps

- ARM and Thumb can share an address; key by `(address, mode)`.
- Literal pools and jump tables live inside the code section. Do not treat
  every code-range word as an instruction.
- Vtable slots may point into the middle of a function that Ghidra merged.
  Accept the RTTI/data seed and create a label there.
- Some “functions” are actually imported stubs (`bx lr` or an IAT jump). Mark
  them as imports, not recompiled code.
- Thumb `bl`/`blx` are two halfwords; decode pairs.
- `pop {..., pc}`, `ldr pc, [sp], #4`, `mov pc, lr` and `bx lr` are returns;
  do not treat them as indirect calls.

## Instruction coverage

Target: ARMv6K ARM and Thumb-1, with VFP only where present.

### ARM

- data processing, shifts, rotates, comparisons;
- multiply and multiply-accumulate (32-bit and 64-bit);
- load/store word/byte/halfword, signed variants, pre/post-index, writeback;
- `ldm`/`stm` all addressing modes, including `sp`/`pc` lists;
- branches, `bl`, `blx` immediate/register, `bx`;
- status register transfers (`mrs`/`msr`) for the flags the game uses;
- `clz`, `rev`, `rev16`, `revsh`, `sxtb`, `sxth`, `uxtb`, `uxth`;
- `swp`/`swpb` if used (map to a lock or single-thread emulation);
- `svc`/`swi` as host exit;
- coprocessor/VFP transfers where needed; otherwise interpret one instruction;
- conditional execution for every instruction.

### Thumb

- Thumb-1 data processing, shifts, loads/stores, `push`/`pop`, `add/sub`;
- conditional and unconditional branches;
- `bl`/`blx` pairs;
- high-register `mov`/`add`/`cmp`, `bx`/`blx`;
- `svc`;
- no Thumb-2 unless the image proves otherwise (ARM11 is ARMv6K, not Thumb-2).

### Semantics that must be exact

- PC reads: ARM `pc = address + 8`, Thumb `pc = address + 4`; generated code
  uses the original address, so helpers add the offset.
- Flag computation for add/sub/logical/shift; carry from barrel shifts; sticky
  `Q`.
- Load/store alignment and endianness.
- `ldm`/`stm` with the base register in the list and writeback.
- Banked registers/mode changes: if the game does not use them, trap and log;
  do not silently ignore.
- VFP rounding and FPSCR; compile generated code with `-ffp-contract=off` if
  VFP is emitted.
- Undefined instructions: emit `interpret` fallback and record the address.

## C emission

- One function per guest function, named `fn_XXXXXXXX` where `XXXXXXXX` is the
  guest address.
- Internal labels `L_XXXXXXXX` for branch targets and resume points.
- Direct calls to known functions; indirect calls through `host->lookup`.
- Memory through `mem_read*`/`mem_write*` with page table pointers cached in
  locals.
- Register values in locals during a function; store back to `ctx` before any
  call, lookup, interpret or return.
- Flag helpers for conditional execution and flag-setting instructions.
- `svc` sets `exit`, `svc`, `r[15]` and returns.
- Budget check at basic-block boundaries.
- Shard files at ~100–200 functions or ~2–4 MiB of C to keep compiler memory
  reasonable.
- Compile with optimization for release and `-O0`/debug for the first
  verification pass.

Generated code must compile as C11 on Linux x86-64, Linux aarch64, and Android
arm64. Guest pointers stay `uint32_t`; the host is 64-bit.

## Verification

### Per-instruction tests

For each instruction class, generate a small state and compare:
registers, flags, memory, and PC/exit reason against an interpreter. Cover
edge cases: carry/overflow, shift by 0/32, unaligned loads, writeback, base in
list, conditional execution.

### Per-function differential tests

Use `3dsrecomp`'s model: run the lifted function and the interpreter from the
same `Context` and memory, compare r0–r15, flags and touched memory. Start with
leaf functions and functions reachable from the loader.

Oracle options:

- Zakuro's ARM interpreter (MIT) via the `3dsrecomp` verify feature;
- Unicorn (GPLv2, dev-only) if it covers the needed ARMv6 instructions;
- EKA2L1/Dynarmic (reference only, GPLv3) for spot checks.

### Boot-trace comparison

Run the recompiled harness and the interpreter on the same asset set with the
same entry point. Compare:

- sequence of function entries;
- writes to the loader manager byte (`+0x9b`);
- asset-open sequence;
- first framebuffer hash.

### Coverage gates

- **P2 gate:** every instruction in the boot path is lifted, or has an explicit
  interpreter fallback with a recorded address and count.
- **P4 gate:** no interpreter fallback from the loader thread to first frame,
  except known coprocessor/undefined instructions.
- **P6 gate:** zero fallback on any function executed during a complete level;
  coverage report proves it.

## Function map and hints

The game is small enough that a complete map is achievable. Build
`build/recomp/functions.tsv` with:

```
address  mode  size  source  status  interpreted_count  notes
```

“Status” is `lifted`, `fallback`, `import`, `data`, or `unknown`. Keep the
Ghidra name alongside the address when available, but the address is the key.

The interpreter hint loop is important: run the game with fallback enabled,
record every address it interprets, add those as seeds, rebuild, repeat. This
is how `3dsrecomp` and GBARecomp close coverage without guessing every function
up front.

## What the lifter must not do

- Do not lift Ghidra's C output.
- Do not assume the decompiled corpus's function boundaries are complete.
- Do not use host pointer sizes for guest pointers.
- Do not let generated code hold host pointers across guest calls.
- Do not silently skip an instruction; every skip must be counted and visible.
- Do not commit generated C derived from the game image.

## P1 spike acceptance

Before the full lifter work:

1. Parse `Bounce3D.exe` with the E32 frontend.
2. Discover one real function (e.g. `FUN_0005a240`, `GameMain`) and its callees.
3. Lift it with the adapted `3dsrecomp` codegen.
4. Compile it into a host harness with a minimal `Context`, page tables and HLE
   no-ops.
5. Run it and verify at least one call/return and one memory access against an
   interpreter.

If that works, proceed to P2. If it does not work within the two-day time box,
invoke the fallback in `risks.md`.
