#!/usr/bin/env python3
"""
The N-Gage `.ntx` texture format.

222 files ship in the game package (the `.hgr` scenes refer to them by
their authoring name, `perfect_star.tga` and so on).

Layout (all scalars little endian):

    0x00  u16   format version, always 0x0104
    0x02  u16   width in pixels
    0x04  u16   height in pixels
    0x06  u16   7 or 15 - the source bit depth the texture was authored at
    0x08  u16   palette entry count
    0x0A  u32   flags
    0x0E  u16[] the palette, when the count is not zero
    ...   bytes  the pixels

A texture with a palette is 8 bit indexed (one byte per pixel); a
texture without one is 16 bit direct (two bytes per pixel).

Usage:
    tools/ntx_format.py <file.ntx> [...]
    tools/ntx_format.py --png <out-dir> <file.ntx> [...]
"""
import struct
import sys
import zlib

VERSION = 0x0104


def parse(data, path="?"):
    if len(data) < 14:
        raise ValueError(f"{path}: too short")
    version, width, height, depth, npal = struct.unpack_from("<5H", data, 0)
    flags = struct.unpack_from("<I", data, 10)[0]
    if version != VERSION:
        raise ValueError(f"{path}: version {version:#06x} != {VERSION:#06x}")

    pos = 14
    palette = []
    if npal:
        palette = list(struct.unpack_from("<%dH" % npal, data, pos))
        pos += 2 * npal
    else:
        width = height = 0

    if npal:
        pixels = data[pos:pos + width * height]
        fmt = "indexed"
    else:
        pixels = data[pos:pos + width * height * 2]
        fmt = "rgb565"

    return {
        "path": path,
        "version": version,
        "width": width,
        "height": height,
        "depth": depth,
        "flags": flags,
        "palette": palette,
        "pixels": pixels,
        "format": fmt,
        "trailing": len(data) - pos - len(pixels),
    }


def palette_rgba(entry):
    """One palette entry to RGBA.

    The entries are ARGB4444: the alpha is in the high nibble and each
    colour channel is four bits.  The device used a 0..240 range for
    every channel, which is exactly 4 bits scaled by sixteen.
    """
    a = (entry >> 12) & 0xF
    r = (entry >> 8) & 0xF
    g = (entry >> 4) & 0xF
    b = entry & 0xF
    return (min(240, r * 16), min(240, g * 16), min(240, b * 16), a * 17)


def to_rgba(info):
    """Expand a texture into 8 bit RGBA rows."""
    w, h = info["width"], info["height"]
    out = bytearray(w * h * 4)
    if info["format"] == "indexed":
        pal = [palette_rgba(e) for e in info["palette"]]
        px = info["pixels"]
        for i in range(w * h):
            idx = px[i] if i < len(px) else 0
            r, g, b, a = pal[idx] if idx < len(pal) else (0, 0, 0, 0)
            o = i * 4
            out[o] = r
            out[o + 1] = g
            out[o + 2] = b
            out[o + 3] = a
    else:
        px = info["pixels"]
        for i in range(w * h):
            v = struct.unpack_from("<H", px, i * 2)[0] if (i * 2 + 1) < len(px) else 0
            o = i * 4
            out[o] = (v >> 11) & 0x1F
            out[o + 1] = (v >> 5) & 0x3F
            out[o + 2] = v & 0x1F
            out[o + 3] = 255
    return bytes(out)


def write_png(path, width, height, rgba):
    def chunk(tag, payload):
        c = tag + payload
        return struct.pack(">I", len(payload)) + c + struct.pack(">I", zlib.crc32(c))

    raw = bytearray()
    for y in range(height):
        raw.append(0)
        raw += rgba[y * width * 4:(y + 1) * width * 4]
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
           + chunk(b"IEND", b""))
    with open(path, "wb") as fh:
        fh.write(png)


def main():
    args = sys.argv[1:]
    outdir = None
    if args and args[0] == "--png":
        outdir = args[1]
        args = args[2:]
    for path in args:
        with open(path, "rb") as fh:
            data = fh.read()
        try:
            info = parse(data, path)
        except ValueError as exc:
            print(f"{path}: {exc}")
            continue
        print("%-42s %4dx%-4d %-7s depth=%d palette=%d flags=%d%s" % (
            path.split("/")[-1], info["width"], info["height"], info["format"],
            info["depth"], len(info["palette"]), info["flags"],
            f"  trailing={info['trailing']}" if info["trailing"] else ""))
        if outdir:
            import os
            os.makedirs(outdir, exist_ok=True)
            name = path.split("/")[-1].rsplit(".", 1)[0] + ".png"
            write_png(os.path.join(outdir, name), info["width"], info["height"],
                      to_rgba(info))
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
