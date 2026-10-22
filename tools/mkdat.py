#!/usr/bin/env python3
"""
Collect the data words the decompiler named after their address.

Ghidra names unnamed data "DAT_<address>", and the corpus refers to
those words by that name.  The words are already in the image, so the port
only needs a symbol for each of them.

Usage:
    tools/mkdat.py <decompiled-dir> <out.tsv>
"""
import glob
import os
import re
import sys

NAME = re.compile(r"\b(DAT_[0-9a-f]{4,8})\b")


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    src, dst = sys.argv[1], sys.argv[2]
    found = set()
    for path in glob.glob(os.path.join(src, "*.c")):
        with open(path, errors="replace") as fh:
            for m in NAME.finditer(fh.read()):
                found.add(m.group(1))
    with open(dst, "w") as fh:
        fh.write("# name\taddress\n")
        for name in sorted(found):
            fh.write("%s\t0x%s\n" % (name, name.split("_")[1]))
    print("data symbols: %d" % len(found))
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
