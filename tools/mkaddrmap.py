#!/usr/bin/env python3
"""
Map the original image's addresses to the port's symbols.

The port compiles the corpus from source, so the original image's
addresses mean nothing in it.  Everything that points into the image -
the vtables above all - has to be rewritten.

Three kinds of address appear in the image:

  * a function the corpus decompiled - it has a C function with the
    same name;
  * an import thunk - the corpus has a file for it, named after the
    DLL and the ordinal;
  * anything else - the corpus has no file for it, because the
    decompiler did not treat it as a function.

This script writes the map so the vtable builder can use it.

Usage:
    tools/mkaddrmap.py <e32> <corpus-dir> <out.tsv>
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e32parse as E


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        return 1
    e32_path, corpus_dir, out_path = sys.argv[1:4]

    h = E.parse(e32_path)
    cb = h["code_base"]

    # ---- the corpus ----
    # A file's name is the address it decompiled, plus the name of the
    # function.  A file for an import thunk is named after the DLL and
    # the ordinal, and its address is the thunk's own.
    out = {}
    for f in sorted(os.listdir(corpus_dir)):
        m = re.match(r"^([0-9a-f]{8})_(.+)\.c$", f)
        if m:
            out[int(m.group(1), 16)] = m.group(2)

    # ---- the import thunks ----
    # The image's import table gives, for every slot, the DLL and the
    # ordinal.  The thunk that jumps through the slot sits right after
    # it in the code section, and the corpus names that thunk's file
    # after the same DLL and ordinal.
    dlls, _ = E.parse_imports(h)
    by_ordinal = {}
    for dll, slots in dlls:
        for iat_off in slots:
            ordinal = E.read_ordinals(h, iat_off)
            by_ordinal.setdefault((dll, ordinal), cb + iat_off)

    # The thunk is the "ldr pc, [pc, #-4]" instruction that follows the
    # slot, so the corpus' file for it sits at the slot's address + 4.
    thunks = {}
    for (dll, ordinal), addr in by_ordinal.items():
        base = dll.split("{")[0].split(".")[0]
        # The ARM C++ runtime's ordinals are the ones the generated
        # glue provides; they are named differently there.
        if base in ("dfpaeabi", "drtaeabi"):
            continue
        thunks[addr] = "%s_ord%d" % (base, ordinal)
        thunks[addr + 4] = "%s_ord%d" % (base, ordinal)

    # The forwarding stubs the decompiler merged away are written by
    # tools/mkforwarders.py; the map needs them as well.
    if len(sys.argv) > 4 and os.path.isdir(sys.argv[4]):
        for f in sorted(os.listdir(sys.argv[4])):
            m = re.match(r"^FUN_([0-9a-f]{8})\.c$", f)
            if m:
                out[int(m.group(1), 16)] = m.group(0)[:-2]

    with open(out_path, "w") as fh:
        fh.write("# address\tsymbol\n")
        for addr in sorted(set(out) | set(thunks)):
            sym = out.get(addr) or thunks.get(addr)
            if sym:
                fh.write("0x%08x\t%s\n" % (addr, sym))

    print("address map: %d corpus functions, %d import thunks" %
          (len(out), len(thunks)))
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
