"""Expand the guest offset table for the existing Vita English ID 101."""
from pathlib import Path
import sys


def expand(src):
    # 51840 stores offsets by language ID, 51850 reads the active offset.
    for pc, old, new in (("000517F0 E3A0404A", 74, 102), ("000517F4 E3A01F4A", 296, 408)):
        prefix = f"/* {pc} */\n    {{\n    uint32_t b = "
        signature = prefix + f"0x{old:08X}u;"
        if src.count(signature) != 1 or src.count("/* 00051840 E7815100 */") != 1:
            raise ValueError("Review Vita locale offsets against the new guest")
        src = src.replace(signature, prefix + f"0x{new:08X}u;")
    return src


if __name__ == "__main__":
    Path(sys.argv[2]).write_text(expand(Path(sys.argv[1]).read_text()))
