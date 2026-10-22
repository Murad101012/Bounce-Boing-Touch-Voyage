#!/usr/bin/env python3
"""
Report the port surface: every external function and symbol the game
needs from the outside world.

The list comes straight from the game's E32 import table (per DLL, per
ordinal) plus the data symbols the corpus references but the image does
not define.  This is the checklist the port has to satisfy.

Usage:
    tools/port_surface.py <game.exe> [elf.symbols.h]
"""
import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e32parse as E


def main():
    game = sys.argv[1]
    syms_path = sys.argv[2] if len(sys.argv) > 2 else None

    h = E.parse(game)
    dlls, _ = E.parse_imports(h)

    total = 0
    print("Imported functions, by DLL")
    print("=========================")
    for dll, slots in sorted(dlls, key=lambda x: x[0]):
        name = dll.split("{")[0].split("[")[0]
        ords = []
        for off in slots:
            o = E.read_ordinals(h, off)
            if o is not None:
                ords.append(o)
        total += len(ords)
        print("  %-14s %3d  %s" % (name, len(ords),
                                   " ".join(str(o) for o in sorted(set(ords)))))
    print("  %-14s %3d" % ("TOTAL", total))

    if not syms_path or not os.path.exists(syms_path):
        return 0

    text = open(syms_path, errors="replace").read()

    # The Ghidra thunk symbols: data the loader has to provide.
    thunks = sorted(set(re.findall(r"\bthunk_EXT_FUN_([0-9a-f]+)\b", text)))
    print()
    print("Loader supplied data symbols: %d" % len(thunks))

    # Every Ghidra data symbol the corpus refers to.
    data = sorted(set(re.findall(r"\b(DAT_[0-9a-f]+)\b", text)))
    print("Data symbols referenced by the corpus: %d" % len(data))

    # Undefined functions: referenced but never defined in the image.
    undef = sorted(set(re.findall(r"\b(FUN_[0-9a-f]+)\b", text)))
    print("Function symbols referenced: %d" % len(undef))
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
