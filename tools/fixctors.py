#!/usr/bin/env python3
"""
Repair the corpus' object constructors.

The SDK's constructors initialise the object the caller has in r0 and
return r0 unchanged.  The decompiler could not see that r0 survives
the call, so it read the return value as a fresh allocation and wrote
the call as a call with no arguments.

Where a caller passes its *own* r0 on, the corpus' version is wrong in
a way that matters: it builds a new object and leaves the caller's
object empty.  The machine code says which case it is - if nothing
writes r0 between the function's entry and the call, the constructor
gets the caller's own r0.

This script rewrites those functions to use their first parameter.

Usage:
    tools/fixctors.py <e32> <corpus-dir> <out-dir>
"""
import os
import re
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e32parse as E
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB

# The SDK's constructors.
CONSTRUCTORS = (0x64D78, 0x64D8C)

# The call the corpus writes for a constructor.
CALL = re.compile(r"=\s*\(\s*undefined4\s*\*\s*\)\s*FUN_(00064d78|00064d8c)\s*\(\s*\)\s*;")


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        return 1
    e32_path, src, dst = sys.argv[1:4]
    os.makedirs(dst, exist_ok=True)

    h = E.parse(e32_path)
    code = h["payload"][h["code_offset"]:h["code_offset"] + h["code_size"]]
    cb = h["code_base"]

    md_arm = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    md_thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    md_arm.detail = True
    md_thumb.detail = True

    def disasm_best(addr):
        """Disassemble at the address; the function is ARM or Thumb."""
        best = None
        for md in (md_arm, md_thumb):
            insns = list(md.disasm(code[addr - cb:addr - cb + 256], addr))
            if best is None or len(insns) > len(best[1]):
                best = (md, insns)
        return best[1]

    fixed = 0
    for f in sorted(os.listdir(src)):
        if not f.endswith(".c"):
            shutil.copy2(os.path.join(src, f), os.path.join(dst, f))
            continue
        text = open(os.path.join(src, f), errors="replace").read()
        m = re.match(r"^([0-9a-f]{8})_", f)
        if not m:
            shutil.copy2(os.path.join(src, f), os.path.join(dst, f))
            continue
        addr = int(m.group(1), 16)

        # Does the function hand its own r0 to a constructor?
        passes_own = False
        for ins in disasm_best(addr):
            if ins.mnemonic in ("bl", "blx"):
                target = ins.operands[0].imm if ins.operands else 0
                if target in CONSTRUCTORS:
                    passes_own = True
                break
            if ins.mnemonic.startswith("pop") and "r0" in ins.op_str:
                pass
            try:
                _, written = ins.regs_access()
            except Exception:
                written = ()
            if 0 in written:
                # r0 was written before the call: the constructor gets
                # something else.
                passes_own = False
                break

        if passes_own:
            # The first parameter is the object.
            pm = re.search(r"^\w[\w ]*\**\s*\w+\s*\(([^,)]*)", text, re.M)
            if pm:
                ids = re.findall(r"[A-Za-z_]\w*", pm.group(1))
                param = ids[-1] if ids else None
            else:
                param = None
            if param in (None, "void"):
                # The function takes no parameter, so the object it
                # passes on is the caller's own - repairing that needs
                # the call chain repaired too.
                param = None
            if param:
                text = CALL.sub(
                    lambda mm: "= (undefined4 *)%s;" % param, text)
                fixed += 1
        with open(os.path.join(dst, f), "w") as fh:
            fh.write(text)

    print("constructors repaired: %d" % fixed)
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
