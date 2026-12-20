#!/usr/bin/env python3
"""
Reconstruct an uncompressed Symbian E32Image.

E32 images with `compression_type == 0x101f7afc` store their code and data
as a single deflate-compressed blob that uses Symbian's non-standard gzip
variant (see tools/flate/).  This tool inflates that blob and writes a
plain E32 whose `compression_type` is zero, so the ordinary E32 tooling
(e32parse / e32toelf) can consume it.

Usage:
    tools/e32_uncompress.py <in.e32> <out.e32> [--raw]
        --raw   also write the inflated payload on its own
"""
import os
import struct
import subprocess
import sys

FLATE_TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                           "flate", "flate_tool")

# E32ImageHeader field list, in file order (see loader/e32img.h).
FIELDS = [
    ("uid1", "I"), ("uid2", "I"), ("uid3", "I"), ("check", "I"),
    ("sig", "4s"), ("header_crc", "I"), ("major", "H"), ("minor", "H"),
    ("compression_type", "I"), ("petran_major", "B"), ("petran_minor", "B"),
    ("petran_build", "H"), ("msb", "I"), ("lsb", "I"), ("flags", "I"),
    ("code_size", "I"), ("data_size", "I"), ("heap_size_min", "I"),
    ("heap_size_max", "I"), ("stack_size", "I"), ("bss_size", "I"),
    ("entry_point", "I"), ("code_base", "I"), ("data_base", "I"),
    ("dll_ref_table_count", "I"), ("export_dir_offset", "I"),
    ("export_dir_count", "I"), ("text_size", "I"), ("code_offset", "I"),
    ("data_offset", "I"), ("import_offset", "I"),
    ("code_reloc_offset", "I"), ("data_reloc_offset", "I"),
    ("priority", "H"), ("cpu", "H"),
]
SIZES = {"I": 4, "H": 2, "B": 1, "4s": 4}


def parse_header(data):
    values = {}
    off = 0
    for name, code in FIELDS:
        size = SIZES[code]
        if code == "4s":
            values[name] = data[off:off + 4]
        elif code == "H":
            values[name] = struct.unpack_from("<H", data, off)[0]
        elif code == "B":
            values[name] = data[off]
        else:
            values[name] = struct.unpack_from("<I", data, off)[0]
        off += size
    return values, off


def uncompress(src, dst, raw_out=None):
    with open(src, "rb") as fh:
        data = fh.read()
    hdr, base = parse_header(data)
    if hdr["sig"] != b"EPOC":
        raise SystemExit("%s: not an E32 image" % src)

    ctype = hdr["compression_type"]
    if ctype == 0:
        with open(dst, "wb") as fh:
            fh.write(data)
        print("%s: already uncompressed" % src)
        return hdr

    header_format = (hdr["flags"] >> 24) & 0xF
    payload_off = base
    uncompressed_size = 0
    if header_format > 0:
        (uncompressed_size,) = struct.unpack_from("<I", data, base)
        payload_off = base + 4
        if header_format == 2:
            payload_off += 16 + 4 + 4 + 2 + 1 + 1
    else:
        # The old layout keeps the size in the four bytes before the payload.
        payload_off = base
        (uncompressed_size,) = struct.unpack_from("<I", data, base - 4)

    if not os.path.exists(FLATE_TOOL):
        flate_dir = os.path.dirname(FLATE_TOOL)
        subprocess.run([
            os.environ.get("CXX", "g++"), "-std=c++17", "-O2",
            "-I", flate_dir, "-o", FLATE_TOOL,
            os.path.join(flate_dir, "main.cpp"),
            os.path.join(flate_dir, "flate.cpp"),
            "-lz",
        ], check=True)

    tmp = dst + ".payload"
    subprocess.run([FLATE_TOOL, src, str(payload_off), str(uncompressed_size), tmp],
                   check=True)
    with open(tmp, "rb") as fh:
        payload = fh.read()
    os.unlink(tmp)
    if len(payload) != uncompressed_size:
        raise SystemExit("inflate size mismatch: %d != %d"
                         % (len(payload), uncompressed_size))

    # Rebuild a plain E32: header (base + extended) + payload.
    out = bytearray(data[:payload_off])
    struct.pack_into("<I", out, FIELDS_OFFSET["compression_type"], 0)
    out += payload
    with open(dst, "wb") as fh:
        fh.write(out)
    if raw_out:
        with open(raw_out, "wb") as fh:
            fh.write(payload)
    print("%s -> %s: %d bytes payload, code_size=%#x data_size=%#x"
          % (src, dst, len(payload), hdr["code_size"], hdr["data_size"]))
    return hdr


# Offset of compression_type inside the header.
FIELDS_OFFSET = {}
_off = 0
for _name, _code in FIELDS:
    FIELDS_OFFSET[_name] = _off
    _off += SIZES[_code]


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    raw_out = None
    if "--raw" in sys.argv:
        raw_out = args[1] + ".payload"
    if len(args) < 2:
        print(__doc__)
        return 1
    uncompress(args[0], args[1], raw_out)
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
