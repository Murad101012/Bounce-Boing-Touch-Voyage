#!/usr/bin/env python3
"""
Explore the body of a N-Gage `.hgr` scene file.

The header and the texture name table are understood (see
docs/formats/hgr.md).  This tool walks the body as far as the structure
is known and dumps what is left, so the next section can be identified
against the shipped files.

Usage:
    tools/hgr_body.py <file.hgr> [...]
"""
import struct
import sys


def read_name(data, pos):
    """u8 length, the name, a NUL."""
    n = data[pos]
    pos += 1
    raw = data[pos:pos + n]
    pos += n
    if pos < len(data) and data[pos] == 0:
        pos += 1
    return raw.decode("latin-1"), pos


def parse(data, path="?"):
    out = {"path": path}
    magic = data[:4]
    if magic != b"hgrf":
        raise ValueError(f"{path}: bad magic {magic!r}")
    version = struct.unpack_from(">H", data, 4)[0]
    scale = struct.unpack_from("<3f", data, 0x18)
    marker = data[0x23:0x27]
    count = struct.unpack_from("<H", data, 0x2A)[0]
    out.update(version=version, scale=scale, marker=marker, ntex=count)

    pos = 0x2C
    names = []
    for _ in range(count):
        name, pos = read_name(data, pos)
        flags = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        names.append((name, flags))
    out["names"] = names
    out["after_names"] = pos

    # ---- the body ----
    body = {}
    pos = out["after_names"]
    body["leading_u16"] = struct.unpack_from(">H", data, pos)[0]
    pos += 2
    nobj = struct.unpack_from(">H", data, pos)[0]
    pos += 2
    objects = []
    for _ in range(nobj):
        name, pos = read_name(data, pos)
        flags = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        objects.append((name, flags))
    body["objects"] = objects
    body["after_objects"] = pos
    out["body"] = body
    out["rest"] = data[pos:]
    return out


def main():
    for path in sys.argv[1:]:
        with open(path, "rb") as fh:
            data = fh.read()
        try:
            info = parse(data, path)
        except Exception as exc:
            print(f"{path}: {exc}")
            continue
        body = info["body"]
        print("=== %s  version %d  scale %s  marker %s  textures %d" % (
            path.split("/")[-1], info["version"],
            ", ".join("%.4f" % s for s in info["scale"]),
            info["marker"].hex(), info["ntex"]))
        print("   objects (%d): %s" % (
            len(body["objects"]),
            ", ".join(n for n, _ in body["objects"][:8])))
        rest = info["rest"]
        print("   body @%#x, %d bytes left; head: %s" % (
            body["after_objects"], len(rest), rest[:48].hex(" ")))
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
