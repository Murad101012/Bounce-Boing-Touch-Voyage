#!/usr/bin/env python3
"""Differential check of a lifted function against Unicorn.

Both sides map the E32 text and data at their original addresses, replace
the first import's IAT slot with a synthetic address, and stop when control
reaches it. The recompiled side is build/recomp/harness; the interpreter is
Unicorn. Registers and flags must match exactly.
"""
import argparse
import re
import struct
import subprocess
import sys
from pathlib import Path

from unicorn import UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, Uc, UcError
from unicorn.arm_const import (
    UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0,
    UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4,
    UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7, UC_ARM_REG_R8,
    UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11, UC_ARM_REG_R12,
    UC_ARM_REG_SP,
)

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import e32parse as E  # noqa: E402

PAGE = 0x1000
STACK_BASE = 0x10000000
STACK_SIZE = 0x100000
RETURN_SENTINEL = 0xFFFFFFF0
STUB_BASE = 0x70000000
STUB_STRIDE = 8
IMAGES = {
    "Bounce3D": ROOT / "build/sis-game/Bounce3D.exe",
}


def align_down(value):
    return value & ~(PAGE - 1)


def align_up(value):
    return (value + PAGE - 1) & ~(PAGE - 1)


def load_imports(path):
    imports = []
    for line in path.read_text().splitlines():
        address, dll, ordinal = line.split("\t")
        imports.append((int(address, 16), dll, int(ordinal)))
    return imports


def run_oracle(image, generated, start, stop_index, budget):
    header = E.parse(str(image))
    code_base = header["code_base"]
    code = header["payload"][header["code_offset"]:header["code_offset"] + header["code_size"]]
    data_base = header["data_base"]
    data = b""
    if header["data_size"]:
        data = header["payload"][header["data_offset"]:header["data_offset"] + header["data_size"]]
    bss_size = header["bss_size"]
    imports = load_imports(generated / "imports.tsv")
    if stop_index >= len(imports):
        raise SystemExit(f"only {len(imports)} imports")

    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.mem_map(align_down(code_base), align_up(len(code)), 7)
    u.mem_write(code_base, code)
    u.mem_map(align_down(data_base), align_up(len(data) + bss_size), 7)
    if data:
        u.mem_write(data_base, data)
    u.mem_map(STACK_BASE, STACK_SIZE, 7)
    u.mem_map(STUB_BASE, PAGE, 7)

    for i, (slot, _dll, _ordinal) in enumerate(imports):
        u.mem_write(slot, struct.pack("<I", STUB_BASE + i * STUB_STRIDE))
    stub_code = struct.pack("<II", 0xE3A00000, 0xE12FFF1E)
    for i in range(len(imports)):
        u.mem_write(STUB_BASE + i * STUB_STRIDE, stub_code)

    reached = {"value": False, "count": 0}
    def on_code(uc, address, size, user):
        if STUB_BASE <= address < STUB_BASE + len(imports) * STUB_STRIDE and (address - STUB_BASE) % STUB_STRIDE == 0:
            if reached["count"] == stop_index:
                reached["value"] = True
                uc.emu_stop()
            else:
                reached["count"] += 1
                uc.reg_write(UC_ARM_REG_R0, 0)
    u.hook_add(UC_HOOK_CODE, on_code)

    u.reg_write(UC_ARM_REG_R0, 0)
    u.reg_write(UC_ARM_REG_R1, 0)
    u.reg_write(UC_ARM_REG_R2, 0)
    u.reg_write(UC_ARM_REG_R3, 0)
    u.reg_write(UC_ARM_REG_SP, STACK_BASE + STACK_SIZE - 0x100)
    u.reg_write(UC_ARM_REG_LR, RETURN_SENTINEL)
    u.reg_write(UC_ARM_REG_CPSR, 0x13)
    u.reg_write(UC_ARM_REG_PC, start & ~1)
    try:
        u.emu_start(start & ~1, 0xFFFFFFFF, count=budget)
    except UcError as error:
        print(f"oracle stopped on unicorn error: {error}", file=sys.stderr)

    regs = [
        u.reg_read(UC_ARM_REG_R0), u.reg_read(UC_ARM_REG_R1), u.reg_read(UC_ARM_REG_R2), u.reg_read(UC_ARM_REG_R3),
        u.reg_read(UC_ARM_REG_R4), u.reg_read(UC_ARM_REG_R5), u.reg_read(UC_ARM_REG_R6), u.reg_read(UC_ARM_REG_R7),
        u.reg_read(UC_ARM_REG_R8), u.reg_read(UC_ARM_REG_R9), u.reg_read(UC_ARM_REG_R10), u.reg_read(UC_ARM_REG_R11),
        u.reg_read(UC_ARM_REG_R12), u.reg_read(UC_ARM_REG_SP), u.reg_read(UC_ARM_REG_LR), u.reg_read(UC_ARM_REG_PC),
    ]
    cpsr = u.reg_read(UC_ARM_REG_CPSR)
    stack = bytes(u.mem_read(STACK_BASE + STACK_SIZE - 0x200, 0x100))
    data_len = len(data) + bss_size
    memory = {
        STACK_BASE + STACK_SIZE - 0x200: stack,
        data_base: bytes(u.mem_read(data_base, data_len)),
    }
    return regs, cpsr, reached["value"], memory


def run_recompiled(harness, generated, start, budget, stop_index):
    result = subprocess.run(
        [str(harness), "--dir", str(generated), "--start", hex(start),
         "--budget", str(budget), "--stop-on-import", "--stop-import", str(stop_index), "--dump-stack", "--quiet-imports"],
        capture_output=True, text=True, check=False,
    )
    text = result.stdout + result.stderr
    regs = {}
    for match in re.finditer(r"r(\d+)\s*=0x([0-9A-Fa-f]+)", text):
        regs[int(match.group(1))] = int(match.group(2), 16)
    flags = {}
    match = re.search(r"n=(\d+) z=(\d+) c=(\d+) v=(\d+)", text)
    if match:
        flags = dict(zip("nzcv", map(int, match.groups())))
    if len(regs) != 16 or not flags:
        raise SystemExit("could not read the recompiled harness state:\n" + text)
    memory = {}
    for match in re.finditer(r"^mem 0x([0-9A-Fa-f]+) ([0-9A-Fa-f]+)$", text, re.MULTILINE):
        memory[int(match.group(1), 16)] = bytes.fromhex(match.group(2))
    return [regs[i] for i in range(16)], flags, memory, text


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--image", default="Bounce3D")
    parser.add_argument("--generated", type=Path, default=ROOT / "build/recomp/game")
    parser.add_argument("--harness", type=Path, default=ROOT / "build/recomp/harness")
    parser.add_argument("--start", type=lambda v: int(v, 0), default=0x5A240)
    parser.add_argument("--stop-import", type=int, default=0)
    parser.add_argument("--budget", type=int, default=100000)
    args = parser.parse_args()

    image = IMAGES.get(args.image, Path(args.image))
    oracle, cpsr, reached, expected_memory = run_oracle(image, args.generated, args.start, args.stop_import, args.budget)
    lifted, flags, actual_memory, output = run_recompiled(args.harness, args.generated, args.start, args.budget, args.stop_import)

    print(f"oracle: reached import {args.stop_import}: {reached}, cpsr=0x{cpsr:08X}")
    bad = False
    for i, (expected, actual) in enumerate(zip(oracle, lifted)):
        mark = "" if expected == actual else "  MISMATCH"
        if expected != actual:
            bad = True
        print(f"r{i:<2} oracle=0x{expected:08X} lifted=0x{actual:08X}{mark}")
    expected_flags = {name: (cpsr >> shift) & 1 for name, shift in zip("nzcv", (31, 30, 29, 28))}
    if expected_flags != flags:
        bad = True
        print(f"flags oracle={expected_flags} lifted={flags}  MISMATCH")
    for address, expected in expected_memory.items():
        actual = actual_memory.get(address)
        if actual is None:
            bad = True
            print(f"memory 0x{address:08X}: lifted did not dump it  MISMATCH")
        elif actual != expected:
            bad = True
            first = next(i for i in range(min(len(actual), len(expected))) if actual[i] != expected[i])
            print(f"memory 0x{address:08X}: first difference at +0x{first:X} "
                  f"oracle={expected[first]:02X} lifted={actual[first]:02X}  MISMATCH")
        else:
            print(f"memory 0x{address:08X}: {len(expected)} bytes match")
    if not reached:
        bad = True
        print("oracle did not reach the requested import")
    if bad:
        print("\nlifted output:\n" + output)
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
