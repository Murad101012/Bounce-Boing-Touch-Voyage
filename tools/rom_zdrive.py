#!/usr/bin/env python3
"""
Read the Z: drive of a Symbian EKA1/EKA2 ROM dump ("SYM.ROM").

The layout follows EKA2L1's loader
(src/emu/loader/src/rom.cpp, src/emu/loader/include/loader/rom.h):

  rom_header at offset 0
      jump[124], restart_vector, eka2_diff0, rom_base, rom_size,
      rom_root_dir_list, kern_data_address, kern_limit, primary_file,
      secondary_file, checksum, ...

  root dir list  (at rom_root_dir_list)
      u32 count
      count x { u32 hardware_variant, u32 addr_lin, rom_dir }

  rom_dir        (at addr_lin - rom_base)
      u32 size
      entries while position < size

  rom_entry      (10-byte header + UCS-2 name)
      u32 size, u32 address_lin, u8 attrib, u8 name_len, u16 name[name_len]
      attrib bit 0x10 marks a directory: its rom_dir lives at
      address_lin - rom_base

Usage:
    tools/rom_zdrive.py <SYM.ROM> [--extract DIR] [--uid 0x2000107A] ...
"""
import os
import struct
import sys

ATTR_DIR = 0x10


class Rom:
    def __init__(self, path):
        with open(path, "rb") as fh:
            self.data = fh.read()
        self.path = path
        d = self.data
        self.jump = d[0:124]
        self.restart_vector = struct.unpack_from("<I", d, 0x7C)[0]
        (self.rom_base, self.rom_size, self.rom_root_dir_list,
         self.kern_data_address, self.kern_limit, self.primary_file,
         self.secondary_file, self.checksum) = struct.unpack_from("<8I", d, 0x8C)

    def off(self, addr):
        return addr - self.rom_base

    def read_dir(self, off):
        """Return the list of entries in a rom_dir at file offset `off`."""
        size = struct.unpack_from("<I", self.data, off)[0]
        p = off + 4
        end = off + size
        out = []
        while p < end and p + 10 <= len(self.data):
            esize, eaddr = struct.unpack_from("<II", self.data, p)
            p += 8
            attrib = self.data[p]
            p += 1
            nlen = self.data[p]
            p += 1
            name = self.data[p:p + 2 * nlen].decode("utf-16-le", "replace")
            p += 2 * nlen
            out.append({"name": name, "size": esize, "addr": eaddr,
                        "attrib": attrib, "is_dir": bool(attrib & ATTR_DIR)})
        return out

    def walk(self, off, prefix=""):
        """Yield (path, entry) for every file and directory."""
        for e in self.read_dir(off):
            path = prefix + e["name"]
            yield path, e
            if e["is_dir"]:
                try:
                    yield from self.walk(self.off(e["addr"]), path + "\\")
                except (struct.error, IndexError):
                    pass

    def root_dirs(self):
        base = self.off(self.rom_root_dir_list)
        count = struct.unpack_from("<I", self.data, base)[0]
        p = base + 4
        out = []
        for _ in range(count):
            hardware_variant, addr_lin = struct.unpack_from("<II", self.data, p)
            p += 8
            try:
                entries = self.read_dir(self.off(addr_lin))
            except struct.error:
                entries = []
            out.append({"hardware_variant": hardware_variant,
                        "addr_lin": addr_lin, "entries": entries})
        return out

    def all_files(self):
        """Yield (path, entry) across every root directory."""
        for rd in self.root_dirs():
            for e in rd["entries"]:
                yield rd, e


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return
    path = args[0]
    rom = Rom(path)
    print(f"{path}")
    print(f"  rom_base      : 0x{rom.rom_base:08X}")
    print(f"  rom_size      : 0x{rom.rom_size:08X} ({rom.rom_size} bytes)")
    print(f"  root dir list : 0x{rom.rom_root_dir_list:08X}")
    print(f"  primary file  : 0x{rom.primary_file:08X}")
    print()

    rds = rom.root_dirs()
    print(f"root directories: {len(rds)}")
    for rd in rds:
        print(f"  hw 0x{rd['hardware_variant']:08X}  addr 0x{rd['addr_lin']:08X}"
              f"  entries: {len(rd['entries'])}")
        for e in rd["entries"][:20]:
            kind = "DIR " if e["is_dir"] else "file"
            print(f"      {kind} {e['name']:<28} size {e['size']:>9}"
                  f"  addr 0x{e['addr']:08X}")

    # Full listing.
    total = 0
    libs = []
    for rd in rds:
        for e in rd["entries"]:
            if e["is_dir"]:
                for p, sub in rom.walk(rom.off(e["addr"]), e["name"] + "\\"):
                    total += 1
                    if p.lower().endswith(".dll"):
                        libs.append((p, sub))
    print()
    print(f"files under the root directories: {total}")
    print(f".dll entries found: {len(libs)}")
    for p, s in libs[:60]:
        print(f"    {p:<50} {s['size']:>9}  0x{s['addr']:08X}")


if __name__ == "__main__":
    main()
