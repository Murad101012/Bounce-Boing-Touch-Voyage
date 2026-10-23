#!/usr/bin/env python3
"""
Write the small forwarding stubs the decompiler merged away.

The game's plugin wrapper is a class whose every virtual function
forwards into the plugin's own descriptor.  The forwarders are a few
bytes long each, and the decompiler folded them into the function
before them, so the corpus has no file for them and the port's
vtables have nothing to point at.

A forwarder has one of two shapes:

  * it reads the descriptor out of the wrapper and calls a slot of the
    descriptor's table, passing the descriptor as the object;
  * it calls one of the wrapper's own slots.

Either way the arguments the game passed come straight through, so
the stub is variadic.

Usage:
    tools/mkforwarders.py <e32> <out-dir> [corpus-dir]
"""
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e32parse as E
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
from capstone.arm import ARM_OP_MEM

# The forwarders live in the wrapper's own code.
FORWARD_RANGE = (0xBC600, 0xBC800)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    e32_path, out_dir = sys.argv[1:3]
    os.makedirs(out_dir, exist_ok=True)

    h = E.parse(e32_path)
    code = h["payload"][h["code_offset"]:h["code_offset"] + h["code_size"]]
    cb = h["code_base"]

    def word(a):
        return struct.unpack("<I", code[a - cb:a - cb + 4])[0]

    # Every vtable the corpus mentions, and the slots it holds.
    ptrs = {}
    legacy = os.path.join(os.path.dirname(os.path.abspath(out_dir)),
                          "legacy", "Bounce3D")
    if not os.path.isdir(legacy) and len(sys.argv) > 3:
        legacy = sys.argv[3]
    if os.path.isdir(legacy):
        for d in sorted(os.listdir(legacy)):
            if not d.endswith(".c"):
                continue
            text = open(os.path.join(legacy, d), errors="replace").read()
            for m in re.finditer(r"&(PTR_[A-Za-z0-9_]+)", text):
                name = m.group(1)
                tail = re.search(r"_([0-9a-f]{6,8})$", name)
                if tail:
                    ptrs[name] = int(tail.group(1), 16)

    wanted = set()
    for name, addr in ptrs.items():
        for i in range(64):
            w = word(addr + i * 4)
            if w == 0:
                break
            t = w & ~1
            if FORWARD_RANGE[0] <= t < FORWARD_RANGE[1]:
                wanted.add(t)

    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    md.detail = True

    count = 0
    for addr in sorted(wanted):
        # Read the forwarder's shape: the loads it makes and the branch
        # it ends with.
        loads = []
        branch = None
        for ins in md.disasm(code[addr - cb:addr - cb + 32], addr):
            if ins.mnemonic == "ldr" and len(ins.operands) == 2:
                op = ins.operands[1]
                if op.type == ARM_OP_MEM:
                    # A load from the stack is not part of the shape.
                    if ins.reg_name(op.mem.base) == "sp":
                        continue
                    loads.append((op.mem.base, op.mem.disp))
            if ins.mnemonic == "bx":
                branch = "bx"
                break
            if ins.mnemonic == "pop" and "pc" in ins.op_str:
                branch = "pop"
                break

        if branch is None:
            # Not a stub: the body has calls or other work in it
            # (FUN_000bc6d8 is the wrapper's open method).
            continue
        if branch == "pop":
            # The tail call: the target is loaded into a register and
            # branched to after the frame is restored.
            slot = None
            for base, disp in loads:
                if disp >= 0x14 and disp % 4 == 0:
                    slot = disp
            if slot is None:
                continue
            body = ("    void *desc = *(void **)((char *)self + 8);\n"
                    "    void *(*fn)(void *, void *, void *, void *) =\n"
                    "        *(void **)((char *)*(void **)desc + %d);\n"
                    "    return fn(desc, a, b, c);\n" % slot)
        else:
            # The first load says where the table lives: from the
            # wrapper's own descriptor at +8, or from the wrapper's own
            # table at +0.
            if not loads:
                continue
            base, disp = loads[0]
            slot = None
            for b2, d2 in loads[1:]:
                if d2 >= 0x14 and d2 % 4 == 0:
                    slot = d2
            if slot is None:
                continue
            if disp == 8:
                # The descriptor: the plugin's table.
                body = ("    void *desc = *(void **)((char *)self + 8);\n"
                        "    void *(*fn)(void *, void *, void *, void *) =\n"
                        "        *(void **)((char *)*(void **)desc + %d);\n"
                        "    return fn(desc, a, b, c);\n" % slot)
            else:
                # The wrapper's own table.
                body = ("    void *(*fn)(void *, void *, void *, void *) =\n"
                        "        *(void **)((char *)*(void **)self + %d);\n"
                        "    return fn(self, a, b, c);\n" % slot)

        name = "FUN_%08x" % addr
        with open(os.path.join(out_dir, "%s.c" % name), "w") as fh:
            fh.write('#include "legacy.h"\n\n')
            fh.write("#include <stdarg.h>\n\n")
            fh.write("/* A forwarding stub of the plugin wrapper.  The\n")
            fh.write(" * decompiler folded it into the function before it. */\n")
            fh.write("void *%s(void *self, ...)\n{\n" % name)
            fh.write("    va_list ap;\n")
            fh.write("    void *a, *b, *c;\n")
            fh.write("    va_start(ap, self);\n")
            fh.write("    a = va_arg(ap, void *);\n")
            fh.write("    b = va_arg(ap, void *);\n")
            fh.write("    c = va_arg(ap, void *);\n")
            fh.write("    va_end(ap);\n")
            fh.write(body)
            fh.write("}\n")
        count += 1

    print("forwarders written: %d" % count)
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
