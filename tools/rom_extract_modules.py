#!/usr/bin/env python3
"""
Extract the E32 modules embedded in a Symbian ROM dump ("SYM.ROM").

ROM modules use EKA2L1's 100-byte `rom_image_header` (no "EPOC"
signature). The file layout is contiguous:

    [100-byte rom_image_header][code][data]

and the linear addresses in the header map to file offsets through
`rom_base`:

    code_offset = code_address - rom_base
    header_offset = code_offset - 100

This script locates every module, rewrites it as a standard 124-byte
on-disk E32 image (so the rest of the toolchain can read it), and reports
the module UIDs.

Usage:
    tools/rom_extract_modules.py <SYM.ROM> <out-dir> [--uid 0x2000107A]
"""
import os
import struct
import sys

ROM_HEADER_SIZE = 100
UID1_EXE = 0x1000007A
UID1_DLL = 0x10000079


def scan_modules(data, rom_base):
    """Yield dicts describing each module found in the ROM image."""
    mods = []
    for off in range(0, len(data) - 0x64, 4):
        uid1, uid2, uid3, cks = struct.unpack_from("<4I", data, off)
        if uid1 not in (UID1_EXE, UID1_DLL):
            continue
        (entry, code_addr, data_addr) = struct.unpack_from("<3I", data, off + 0x10)
        (code_size, text_size, data_size, bss_size) = struct.unpack_from(
            "<4i", data, off + 0x1C)
        if not (0 < code_size < 0x800000):
            continue
        code_off = code_addr - rom_base
        if code_off != off + ROM_HEADER_SIZE:
            continue
        if off + ROM_HEADER_SIZE + code_size > len(data):
            continue
        mods.append({
            "offset": off, "uid1": uid1, "uid2": uid2, "uid3": uid3,
            "checksum": cks, "entry": entry, "code_addr": code_addr,
            "data_addr": data_addr, "code_size": code_size,
            "text_size": text_size, "data_size": data_size,
            "bss_size": bss_size,
        })
    return mods


def to_on_disk_e32(m, data):
    """Build a standard 124-byte on-disk E32 image from a ROM module."""
    off = m["offset"]
    code = data[off + ROM_HEADER_SIZE: off + ROM_HEADER_SIZE + m["code_size"]]
    dsize = max(0, m["data_size"])
    dbase = data[off + ROM_HEADER_SIZE + m["code_size"]:
                 off + ROM_HEADER_SIZE + m["code_size"] + dsize]

    hdr = bytearray(124)
    struct.pack_into("<4I", hdr, 0x00, m["uid1"], m["uid2"], m["uid3"],
                      m["checksum"])
    hdr[0x10:0x14] = b"EPOC"
    struct.pack_into("<I", hdr, 0x14, 0)              # header crc
    struct.pack_into("<I", hdr, 0x18, 0)              # module version
    struct.pack_into("<I", hdr, 0x1C, 0)              # compression: none
    struct.pack_into("<I", hdr, 0x20, 0)              # tools version
    struct.pack_into("<Q", hdr, 0x24, 0)              # timestamp
    struct.pack_into("<I", hdr, 0x2C, 0)              # flags
    struct.pack_into("<I", hdr, 0x30, m["code_size"])
    struct.pack_into("<I", hdr, 0x34, m["data_size"])
    struct.pack_into("<I", hdr, 0x38, 0)              # heap min
    struct.pack_into("<I", hdr, 0x3C, 0)              # heap max
    struct.pack_into("<I", hdr, 0x40, 0)              # stack size
    struct.pack_into("<I", hdr, 0x44, m["bss_size"])
    struct.pack_into("<I", hdr, 0x48, m["entry"])
    struct.pack_into("<I", hdr, 0x4C, m["code_addr"])
    struct.pack_into("<I", hdr, 0x50, m["data_addr"])
    struct.pack_into("<I", hdr, 0x54, 0)              # dll ref count
    struct.pack_into("<I", hdr, 0x58, 0)              # export offset
    struct.pack_into("<I", hdr, 0x5C, 0)              # export count
    struct.pack_into("<I", hdr, 0x60, m["text_size"])
    struct.pack_into("<I", hdr, 0x64, 124)            # code offset
    struct.pack_into("<I", hdr, 0x68, 124 + len(code))  # data offset
    struct.pack_into("<I", hdr, 0x6C, 0)              # import offset
    struct.pack_into("<I", hdr, 0x70, 0)              # code reloc offset
    struct.pack_into("<I", hdr, 0x74, 0)              # data reloc offset
    struct.pack_into("<H", hdr, 0x78, 350)            # priority
    struct.pack_into("<H", hdr, 0x7A, 0x2000)        # cpu: ARM
    return bytes(hdr) + code + dbase


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    want_uid = None
    for a in sys.argv[1:]:
        if a.startswith("--uid"):
            want_uid = int(a.split("=", 1)[1], 0) if "=" in a else None
    if len(args) < 2:
        print(__doc__)
        return

    rom_path, out_dir = args[0], args[1]
    with open(rom_path, "rb") as fh:
        data = fh.read()
    rom_base = struct.unpack_from("<I", data, 0x8C)[0]

    mods = scan_modules(data, rom_base)
    print(f"{rom_path}: {len(mods)} modules, rom_base 0x{rom_base:08X}")

    os.makedirs(out_dir, exist_ok=True)
    index = []
    for m in mods:
        e32 = to_on_disk_e32(m, data)
        name = "mod_%08X.elf" % m["uid3"]
        path = os.path.join(out_dir, name)
        with open(path, "wb") as fh:
            fh.write(e32)
        index.append((m["uid3"], m["uid1"], m["code_size"], m["data_size"],
                      path))
        if want_uid is not None and m["uid3"] == want_uid:
            print(f"  MATCH uid3=0x{m['uid3']:08X} -> {path}")

    with open(os.path.join(out_dir, "index.tsv"), "w") as fh:
        fh.write("uid3\tkind\tcode_size\tdata_size\tfile\n")
        for uid3, uid1, cs, ds, path in index:
            kind = "DLL" if uid1 == UID1_DLL else "EXE"
            fh.write(f"0x{uid3:08X}\t{kind}\t{cs}\t{ds}\t{path}\n")
    print(f"  wrote {len(mods)} modules to {out_dir}")


if __name__ == "__main__":
    main()
