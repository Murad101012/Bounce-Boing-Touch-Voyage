#!/usr/bin/env python3
"""Rebase an uncompressed E32 image to a new code base.

Parses the code relocation section with the EKA2L1 block layout
({size, num} section header, then {base, size} blocks with u16
(type:4, offset:12) entries; target = old_code_base + base + offset),
adds DELTA to every targeted word that currently points inside the old
code range, and rewrites code_base/entry/exports in a copy.

Usage: rebase_e32.py <input.e32> <new-code-base-hex> <output.e32>
"""
import struct
import sys


def u32(b, o):
    return struct.unpack('<I', b[o:o + 4])[0]


def main():
    src, new_base_s, dst = sys.argv[1], sys.argv[2], sys.argv[3]
    new_base = int(new_base_s, 0)
    d = bytearray(open(src, 'rb').read())
    if d[0x10:0x14] != b'EPOC':
        sys.exit('not an E32 image')

    code_size = u32(d, 0x30)
    code_off = u32(d, 0x64)
    code_base = u32(d, 0x4C)
    entry_off = u32(d, 0x48)
    export_off = u32(d, 0x58)
    export_count = u32(d, 0x5C)
    reloc = u32(d, 0x70)
    delta = (new_base - code_base) & 0xFFFFFFFF

    size, _num = u32(d, reloc), u32(d, reloc + 4)
    at, end = reloc + 8, reloc + 8 + size
    blocks, targets = 0, []
    while at + 8 <= end:
        base, bsz = u32(d, at), u32(d, at + 4)
        if bsz < 8 or bsz % 2 or at + bsz > end:
            sys.exit(f'bad block at {at:#x}')
        for i in range((bsz - 8) // 2):
            e = struct.unpack('<H', d[at + 8 + i * 2:at + 10 + i * 2])[0]
            if e:
                targets.append(code_off + base + (e & 0xFFF))
        at += bsz
        blocks += 1

    patched, skipped = 0, []
    for fo in targets:
        w = u32(d, fo)
        if code_base <= w < code_base + code_size:
            struct.pack_into('<I', d, fo, (w + delta) & 0xFFFFFFFF)
            patched += 1
        else:
            skipped.append((fo, w))
    print(f'blocks={blocks} patched={patched} skipped={len(skipped)}')
    for fo, w in skipped[:10]:
        print(f'  skip file+{fo:#x} (vaddr {code_base + (fo - code_off):#x}) word={w:#x}')

    # Rewrite header bases (V header field offsets, verified against e32parse).
    struct.pack_into('<I', d, 0x4C, new_base)
    # NOTE: do NOT rewrite the export table: its words live inside the
    # code section and are covered by relocation entries like any other
    # absolute word, so the loop above already rebased them exactly once.
    # (Rewriting them here double-patches.) Same for entry_point/data.
    open(dst, 'wb').write(d)
    print(f'wrote {dst} code_base={new_base:#x} delta={delta:#x}')


main()
