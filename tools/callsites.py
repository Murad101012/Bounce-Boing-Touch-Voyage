#!/usr/bin/env python3
"""
Show the register setup of the platform (runtime/ngiutil/ArenaEnv) calls in
the decompiled game.

The decompiler guesses argument counts for the import stubs; this script
disassembles the call sites with capstone and prints the instructions that
set r0-r3 before each call, so the real signature can be read off.

Symbian E32 calls an imported function by loading the import address table
slot into a register and branching to it, so the script resolves the
`ldr rN, [pc, #imm]` / `blx rN` pair back to the imported name.

Usage:
    tools/callsites.py <game.exe> <elf> <function-address> [stub-name ...]
"""
import os
import struct
import subprocess
import sys

import capstone

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e32parse as E

DEFAULT_STUBS = ("runtime_ord", "ngiutil_ord", "ArenaEnv_ord", "BBVdl_ord",
                 "dfpaeabi_ord", "libstdcpp_ord", "libc_ord", "libm_ord",
                 "euser_ord", "drtaeabi_ord", "libz_ord", "libpthread_ord")


def load_elf(path):
    with open(path, "rb") as fh:
        data = fh.read()
    e_shoff = struct.unpack_from("<I", data, 0x20)[0]
    e_shentsize = struct.unpack_from("<H", data, 0x2e)[0]
    e_shnum = struct.unpack_from("<H", data, 0x30)[0]
    e_shstrndx = struct.unpack_from("<H", data, 0x32)[0]

    def section(idx):
        off = e_shoff + idx * e_shentsize
        sh_name, sh_type = struct.unpack_from("<II", data, off)
        sh_addr, sh_offset, sh_size = struct.unpack_from("<III", data, off + 12)
        return sh_name, sh_type, sh_addr, sh_offset, sh_size

    _, _, _, str_off, str_size = section(e_shstrndx)
    strtab = data[str_off:str_off + str_size]
    sections = []
    for i in range(e_shnum):
        sh_name, sh_type, sh_addr, sh_offset, sh_size = section(i)
        name = strtab[sh_name:strtab.index(b"\0", sh_name)].decode()
        sections.append((name, sh_type, sh_addr, sh_offset, sh_size))
    return data, sections


def load_symbols(path):
    out = subprocess.run(["readelf", "-sW", path], capture_output=True, text=True).stdout
    syms = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) < 8 or not parts[0].endswith(":"):
            continue
        try:
            value = int(parts[1], 16)
        except ValueError:
            continue
        name = parts[7]
        if name and value:
            syms.setdefault(name, value)
    return syms


def by_address(syms):
    """Reverse map: address -> symbol name (first name wins)."""
    out = {}
    for name, value in syms.items():
        out.setdefault(value, name)
    return out


def iat_map(game_exe):
    """{iat_slot_address_in_code_space: 'dll_ordN'} for the game."""
    h = E.parse(game_exe)
    out = {}
    dlls, _ = E.parse_imports(h)
    for dll, slots in dlls:
        base = E.clean_name(dll) if hasattr(E, "clean_name") else dll.split("{")[0].split("[")[0]
        for off in slots:
            ordinal = E.read_ordinals(h, off)
            out[h["code_base"] + off] = "%s_ord%s" % (base, ordinal)
    return out


def main():
    game_exe, elf_path, func = sys.argv[1], sys.argv[2], sys.argv[3]
    wanted = sys.argv[4:] or list(DEFAULT_STUBS)
    data, sections = load_elf(elf_path)
    syms = load_symbols(elf_path)
    sym_by_addr = by_address(syms)
    iat = iat_map(game_exe)

    text = next(s for s in sections if s[0] == ".text")
    _, _, addr, off, size = text
    code = data[off:off + size]

    start = int(func, 16)
    limit = 0x4000
    for name, value in syms.items():
        if value > start and value - start < limit and name.startswith("FUN_"):
            limit = value - start

    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_ARM)
    insns = list(md.disasm(code[start - addr:start - addr + limit], start))

    for i, ins in enumerate(insns):
        name = None
        reg = ins.op_str.strip()
        if ins.mnemonic == "bl" and reg.startswith("#"):
            # A local thunk: "ldr pc, [pc, #-4]" jumps to the address
            # stored in the import address table slot right after it.
            try:
                thunk = int(reg[1:], 0)
            except ValueError:
                continue
            if thunk + 8 <= len(code) + addr:
                word = struct.unpack_from("<I", code, thunk + 4 - addr)[0]
                name = sym_by_addr.get(word)
        elif ins.mnemonic == "blx" and reg.startswith("r"):
            # Find the ldr that filled this register.
            for back in reversed(insns[max(0, i - 12):i]):
                if not back.mnemonic.startswith("ldr"):
                    continue
                if not back.op_str.startswith(reg + ","):
                    continue
                try:
                    imm = int(back.op_str.split("#")[-1], 0)
                except ValueError:
                    continue
                slot = back.address + 8 + imm
                if slot + 4 <= len(code) + addr:
                    value = struct.unpack_from("<I", code, slot - addr)[0]
                    name = sym_by_addr.get(value)
                if name is None:
                    name = iat.get(slot) or iat.get(slot - 4)
                break
        if name is None or not any(name.startswith(w) for w in wanted):
            continue
        print("=== %s @ %s" % (name, ins.address))
        for back in insns[max(0, i - 9):i + 1]:
            mark = "  >>" if back.address == ins.address else "    "
            print("%s %08x: %-8s %s" % (mark, back.address, back.mnemonic, back.op_str))
        print()


if __name__ == "__main__":
    main()
