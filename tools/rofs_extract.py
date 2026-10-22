#!/usr/bin/env python3
"""
Extract the Z: drive of a Symbian OS 9.x (S60v3) device firmware.

Nokia S60v3 firmwares ship as `.fpsx` containers (Nokia "Flash Package")
holding a ROFS/ROFX read-only filesystem image. The image is *not* stored
contiguously: the FPSX block tree splits it into 512-aligned CODE blocks
that must be concatenated, with the leading zero padding of the first
block stripped.

Formats follow EKA2L1's loader:
  src/emu/loader/src/fpsx.cpp          - the FPSX container
  src/emu/loader/src/rofs.cpp          - the ROFS/ROFX filesystem
  src/emu/system/src/installation/firmware.cpp - how the ROM is assembled

Usage:
    tools/rofs_extract.py <firmware.fpsx> <out-dir> [--list] [--only SUBSTR]
"""
import os
import re
import struct
import sys

ROFS_MODERN_VERSION = 0x200

# content_type
CONTENT_TYPE_CODE = 84
CONTENT_TYPE_UNK1 = 86
CONTENT_TYPE_DATA_CERT = 93

# block_type
BLOCK_BINARY = 0x17
BLOCK_ROFS_HASH = 0x27
BLOCK_CORE_CERT = 0x28
BLOCK_H2E = 0x2E
BLOCK_H30 = 0x30
BLOCK_H3A = 0x3A
BLOCK_H49 = 0x49

# Per block type: the field list between size_ and the end of the header.
# ("f", flash) ("u", unk) ("c", checksum) ("p", padding, must be 1)
# ("h", sha1) ("d", description) ("x", unknown blob)
# ("D", data_size) ("O", data_offset_to_extract)  -- the last two are
# big-endian in the file.  The header's size_ counts the bytes that follow
# the size_ byte itself.
BLOCK_FIELDS = {
    BLOCK_BINARY:    "fucpDO",
    BLOCK_ROFS_HASH: "hd fucDO".replace(" ", ""),
    BLOCK_CORE_CERT: "hdfucDOhu",
    BLOCK_H2E:       "fucdDO",
    BLOCK_H30:       "fucxDO",
    BLOCK_H3A:       "fucdDO",
    BLOCK_H49:       "DcxO",
}
FIELD_SIZES = {"f": 1, "u": 2, "c": 2, "p": 1, "h": 20, "d": 12, "x": 18,
               "D": 4, "O": 4}


def align(value, boundary):
    return (value + boundary - 1) // boundary * boundary


def parse_fpsx(data):
    """Parse the FPSX container into (blocks, roots)."""
    if len(data) < 9:
        return [], []
    magic = data[0]
    if not (176 <= magic <= 178):
        raise ValueError("not an FPSX container (magic %d)" % magic)
    # The FPSX header stores its scalars big-endian (EKA2L1 byte-swaps
    # them on a little-endian host).
    header_size = struct.unpack_from(">I", data, 1)[0]
    tlv_num = struct.unpack_from(">I", data, 5)[0]

    pos = header_size + 5
    n = len(data)
    blocks = []
    while pos + 3 <= n:
        ctype = data[pos]
        btype = data[pos + 2]
        crr = pos + 3
        size = data[crr]
        spec = BLOCK_FIELDS.get(btype)
        if spec is None:
            break
        o = crr + 1
        desc = ""
        data_size = data_offset = 0
        for code in spec:
            width = FIELD_SIZES[code]
            if code == "d":
                desc = data[o:o + width].split(b"\x00")[0].decode("ascii", "replace")
            elif code == "D":
                data_size = struct.unpack_from(">I", data, o)[0]
            elif code == "O":
                data_offset = struct.unpack_from(">I", data, o)[0]
            o += width
        if o + 8 > n:
            break
        data_offset_in_stream = crr + size + 2
        blk = {
            "ctype": ctype,
            "btype": btype,
            "description": desc,
            "data_size": data_size,
            "data_offset_to_extract": data_offset,
            "data_offset_in_stream": data_offset_in_stream,
        }
        blocks.append(blk)
        pos = data_offset_in_stream + align(data_size, 512)
    return blocks, tlv_num


def build_roots(blocks):
    """Reproduce EKA2L1's block_tree::add grouping."""
    roots = []
    current = None   # the last block added, for the containment test
    root = None
    for blk in blocks:
        starts_root = False
        if current is None:
            starts_root = True
        elif current["ctype"] == CONTENT_TYPE_CODE and blk["ctype"] == CONTENT_TYPE_DATA_CERT:
            starts_root = True
        elif not (current["data_offset_to_extract"] <= blk["data_offset_to_extract"]
                  <= current["data_offset_to_extract"] + current["data_size"]):
            starts_root = True
        if starts_root:
            root = {"code": [], "cert": [], "unk": []}
            roots.append(root)
        key = {CONTENT_TYPE_CODE: "code", CONTENT_TYPE_DATA_CERT: "cert",
               CONTENT_TYPE_UNK1: "unk"}.get(blk["ctype"])
        if key:
            root[key].append(blk)
        current = blk
    return roots


def assemble_rofs(data, root):
    """Concatenate a root's CODE blocks into the ROFS image."""
    image = bytearray()
    for blk in root["code"]:
        off = blk["data_offset_in_stream"]
        chunk = data[off:off + blk["data_size"]]
        if not image:
            # The first block is zero-padded to a flash boundary; strip it.
            start = 0
            while start < len(chunk) and chunk[start] == 0:
                start += 1
            chunk = chunk[start:]
        image += chunk
    return bytes(image)


def read_rofs_header(img, base=0):
    magic = img[base:base + 4]
    if magic not in (b"ROFS", b"ROFX"):
        return None
    (header_size,) = struct.unpack_from("<B", img, base + 4)
    (version,) = struct.unpack_from("<H", img, base + 6)
    dto, dts, dfo, dfs = struct.unpack_from("<4I", img, base + 8)
    (img_size,) = struct.unpack_from("<I", img, base + 36)
    return {
        "magic": magic.decode(), "header_size": header_size, "version": version,
        "dir_tree_offset": dto, "dir_tree_size": dts,
        "dir_file_entries_offset": dfo, "dir_file_entries_size": dfs,
        "img_size": img_size,
    }


def read_rofs_entry(img, off, version):
    """Read one rofs_entry -> ((name, file_size, file_addr), next_offset)."""
    start = off
    struct_size = struct.unpack_from("<H", img, off)[0]
    if struct_size == 0 or start + struct_size > len(img):
        return None, off
    o = off + 2
    if version >= ROFS_MODERN_VERSION:
        o += 12  # uids
        o += 4   # uid_check
    name_offset = img[o]; o += 1
    o += 1  # att
    file_size = struct.unpack_from("<I", img, o)[0]; o += 4
    file_addr = struct.unpack_from("<I", img, o)[0]; o += 4
    o += 1  # att_extra
    name_len = img[o]; o += 1
    name_pos = start + name_offset
    name = img[name_pos:name_pos + name_len * 2].decode("utf-16-le", "replace")
    if version < ROFS_MODERN_VERSION:
        o += (4 - o) & 3
    else:
        o = start + struct_size
    return (name, file_size, file_addr), start + struct_size


def read_rofs_dir(img, off, version, file_offset, prefix, out):
    start = off
    struct_size = struct.unpack_from("<H", img, off)[0]
    o = off + 2 + 1 + 1
    file_block_addr = struct.unpack_from("<I", img, o)[0]; o += 4
    file_block_size = struct.unpack_from("<I", img, o)[0]; o += 4

    count = 0
    if file_block_addr != file_offset:
        p = file_block_addr - file_offset
        end = p + file_block_size
        while p < end:
            entry, p = read_rofs_entry(img, p, version)
            if entry is None:
                break
            name, size, addr = entry
            out.append((prefix + name, size, addr - file_offset))
            count += 1

    while o - start < struct_size:
        entry, o = read_rofs_entry(img, o, version)
        if entry is None:
            break
        name, _size, addr = entry
        count += read_rofs_dir(img, addr, version, file_offset,
                                prefix + name + "\\", out)
    return count


def extract(fw_path, outdir, only=None, listing=False):
    with open(fw_path, "rb") as fh:
        data = fh.read()
    blocks, tlv = parse_fpsx(data)
    roots = build_roots(blocks)
    print(f"{os.path.basename(fw_path)}: {len(data)} bytes, {tlv} TLV entries, "
          f"{len(blocks)} blocks, {len(roots)} roots")

    for i, root in enumerate(roots):
        cert = root["cert"][0] if root["cert"] else None
        desc = cert["description"] if cert else "-"
        size = sum(b["data_size"] for b in root["code"])
        print(f"  root {i}: {len(root['code'])} code, {len(root['cert'])} cert "
              f"({desc}) {size} bytes")

    # Pick the ROFS/ROFX root: the cert block describes it.
    target = None
    for root in roots:
        cert = root["cert"][0] if root["cert"] else None
        if cert and cert["btype"] == BLOCK_ROFS_HASH and \
                ("ROFS" in cert["description"] or "ROFX" in cert["description"]):
            target = root
            break
    if target is None and len(roots) == 1:
        target = roots[0]  # UDA style: single root
    if target is None:
        print("no ROFS/ROFX root found")
        return 1

    img = assemble_rofs(data, target)
    hdr = read_rofs_header(img)
    if not hdr:
        print("assembled image has no ROFS header (first bytes: %s)"
              % img[:16].hex(" "))
        return 1
    print(f"  image: {hdr['magic']} v{hdr['version']:#x} "
          f"({len(img)} bytes) dir_tree@{hdr['dir_tree_offset']:#x}")

    file_offset = hdr["dir_tree_offset"] - hdr["header_size"]
    entries = []
    n = read_rofs_dir(img, hdr["dir_tree_offset"], hdr["version"],
                      file_offset, "", entries)
    print(f"  {n} files")
    if listing:
        for name, size, addr in sorted(entries):
            print(f"    {size:>9}  {name}")
        return 0

    written = 0
    for name, size, addr in entries:
        if only and only.lower() not in name.lower():
            continue
        dest = os.path.join(outdir, name.replace("\\", os.sep))
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, "wb") as fh:
            fh.write(img[addr:addr + size])
        written += 1
    print(f"  wrote {written} files to {outdir}")
    return 0


def main():
    args = sys.argv[1:]
    listing = "--list" in args
    only = None
    if "--only" in args:
        only = args[args.index("--only") + 1]
    args = [a for a in args if not a.startswith("--") and a != only]
    if len(args) < 2:
        print(__doc__)
        return 1
    return extract(args[0], args[1], only=only, listing=listing)


if __name__ == "__main__":
    sys.exit(main() or 0)
