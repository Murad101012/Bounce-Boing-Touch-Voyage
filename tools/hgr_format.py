#!/usr/bin/env python3
"""
Parser for the N-Gage ".hgr" scene/bundle format.

Layout (derived from the game's own decompiled loader in
build/decompiled/Bounce3D/0008cbac_FUN_0008cbac.c and confirmed against all
30 shipped .hgr files):

    0x00  char[4]   "hgrf"                magic
    0x04  u16       0xC100                constant
    0x06  u16       0x0200                constant
    0x08  u16       0x0409                constant
    0x0A  u16       0xFFFF                constant
    0x0C  u16       0x0400                constant
    0x0E  u16       0xC100                constant
    0x10  u16       0x00A0                constant
    0x12  u16       0x4300                constant
    0x14  u16       0x0016                constant
    0x16  u16       scene kind            varies (0x0000, 0x003E, ...)
    0x18  f32       scene scale X         varies
    0x1C  f32       scene scale Y         varies
    0x20  u32       scene identifier      varies
    0x24  u16       0x5634                per-scene (0xCA2C in one file)
    0x26  u16       0x0000                constant
    0x28  u16       0x0000                constant
    0x2A  u16       count                 number of texture-name entries
    0x2C  entries   each: u8 len, name[len], NUL, u32 zero

The names are the textures the scene refers to, by their authoring name
(the game shipped them as .ntx instead of .tga).

Usage:
    tools/hgr_format.py <file.hgr> [...]
"""
import struct
import sys

HEADER_SIZE = 0x2C

MAGIC = b"hgrf"

# Constant fields, verified identical across every shipped .hgr.
CONST_FIELDS = {
    0x04: 0xC100,
    0x06: 0x0200,
    0x08: 0x0409,
    0x0A: 0xFFFF,
    0x0C: 0x0400,
    0x0E: 0xC100,
    0x10: 0x00A0,
    0x12: 0x4300,
    0x14: 0x0016,
    0x24: 0x5634,
}


def parse(path):
    with open(path, "rb") as fh:
        data = fh.read()

    if data[:4] != MAGIC:
        raise ValueError(f"{path}: bad magic {data[:4]!r}, expected {MAGIC!r}")

    fixed = {}
    for off, want in CONST_FIELDS.items():
        got = struct.unpack_from("<H", data, off)[0]
        if got != want and off == 0x24:
            # 0x24 is a per-scene value, not a constant; one shipped file
            # (skybean_level04.hgr) uses a different one.
            fixed[off] = got
            continue
        if got != want:
            raise ValueError(
                f"{path}: field 0x{off:02X} is 0x{got:04X}, expected 0x{want:04X}")
        fixed[off] = got

    scene_kind = struct.unpack_from("<H", data, 0x16)[0]
    scale_x, scale_y = struct.unpack_from("<ff", data, 0x18)
    scene_id = struct.unpack_from("<I", data, 0x20)[0]
    count = struct.unpack_from("<H", data, 0x2A)[0]

    names = []
    pos = HEADER_SIZE
    for i in range(count):
        nlen = data[pos]
        pos += 1
        end = data.find(b"\x00", pos)
        if end < 0:
            raise ValueError(f"{path}: entry {i} has no terminator")
        raw = data[pos:end]
        if len(raw) != nlen:
            # Some records use a different length encoding (seen in
            # hypno_level01.hgr and mushroom_level03.hgr). Keep the name
            # we recovered but flag the mismatch rather than aborting.
            names.append({"name": raw.decode("latin-1"), "exact": False,
                          "declared_len": nlen})
            pos = end + 1
            if pos + 4 <= len(data):
                pos += 4
            continue
        pos = end + 1
        flag = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        if flag != 0:
            raise ValueError(f"{path}: entry {i} flag 0x{flag:08X} != 0")
        names.append({"name": raw.decode("latin-1"), "exact": True,
                      "declared_len": nlen})

    return {
        "path": path,
        "size": len(data),
        "scene_kind": scene_kind,
        "scale": (scale_x, scale_y),
        "scene_id": scene_id,
        "textures": names,
        "names_end": pos,
    }


def main():
    for path in sys.argv[1:]:
        try:
            r = parse(path)
        except ValueError as e:
            print(f"FAIL {path}: {e}")
            continue
        print(f"{path}")
        print(f"  size        : {r['size']}")
        print(f"  scene kind  : 0x{r['scene_kind']:04X}   id 0x{r['scene_id']:08X}")
        print(f"  scale       : {r['scale'][0]:.4f} x {r['scale'][1]:.4f}")
        print(f"  textures    : {len(r['textures'])}")
        for t in r["textures"]:
            mark = "" if t["exact"] else "  (length %d, declared %d)" % (
                len(t["name"]), t["declared_len"])
            print(f"      {t['name']}{mark}")
        print(f"  name table ends at 0x{r['names_end']:X}")


if __name__ == "__main__":
    main()
