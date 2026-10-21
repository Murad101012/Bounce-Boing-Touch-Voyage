#!/usr/bin/env python3
"""
Symbian E32Image parser.

Parses the E32ImageHeader (124 bytes) and the V extension (156 bytes),
reports section offsets, CPU type, compression, and decodes the import
section (DLL name + ordinal) and export table.

Reference: Symbian OS Internals, E32ImageHeaderV layout.
"""
import struct
import sys
import zlib

UID1_EXE = 0x1000007A
UID1_DLL = 0x10000079
UID1_APP = 0x10000037

COMPRESSION_NONE = 0x00000000
COMPRESSION_DEFLATE = 0x101F7AFC
COMPRESSION_BYTEPAIR = 0x102822AA

CPU_NAMES = {
    0x1000: "x86", 0x2000: "ARM", 0x2001: "ARMv4", 0x2002: "ARMv5",
    0x2003: "ARMv6", 0x3000: "MIPS", 0x4000: "WINS", 0x5000: "MCORE",
}

# header field: (offset, struct code)
HEADER_FIELDS = [
    ("uid1", 0x00, "I"), ("uid2", 0x04, "I"), ("uid3", 0x08, "I"),
    ("uid_checksum", 0x0C, "I"), ("signature", 0x10, "4s"),
    ("header_crc", 0x14, "I"), ("module_version", 0x18, "I"),
    ("compression_type", 0x1C, "I"), ("tools_version", 0x20, "I"),
    ("timestamp", 0x24, "Q"), ("flags", 0x2C, "I"),
    ("code_size", 0x30, "I"), ("data_size", 0x34, "I"),
    ("heap_size_min", 0x38, "I"), ("heap_size_max", 0x3C, "I"),
    ("stack_size", 0x40, "I"), ("bss_size", 0x44, "I"),
    ("entry_point", 0x48, "I"), ("code_base", 0x4C, "I"),
    ("data_base", 0x50, "I"), ("dll_ref_count", 0x54, "I"),
    ("export_offset", 0x58, "I"), ("export_count", 0x5C, "I"),
    ("text_size", 0x60, "I"), ("code_offset", 0x64, "I"),
    ("data_offset", 0x68, "I"), ("import_offset", 0x6C, "I"),
    ("code_reloc_offset", 0x70, "I"), ("data_reloc_offset", 0x74, "I"),
    ("priority", 0x78, "H"), ("cpu_identifier", 0x7A, "H"),
]

V_FIELDS = [
    ("uncompressed_size", 0x7C, "I"), ("secure_id", 0x80, "I"),
    ("vendor_id", 0x84, "I"), ("capabilities", 0x88, "II"),
    ("exception_descr", 0x90, "I"), ("spare2", 0x94, "I"),
]


class E32Error(Exception):
    pass


def bytepair_decompress(data, unpacked_size):
    """Symbian bytepair expansion."""
    if len(data) < 17:
        raise E32Error("bytepair payload too small")
    unpacked = struct.unpack_from("<I", data, 12)[0]
    marker = data[16]
    if marker == 0:
        pairs = 256
        table_off = 17
    else:
        pairs = marker
        table_off = 17
    table = data[table_off:table_off + pairs * 2]
    if len(table) < pairs * 2:
        raise E32Error("bytepair table truncated")
    out = bytearray()
    i = table_off + pairs * 2
    n = len(data)
    while i < n and len(out) < unpacked:
        b = data[i]
        i += 1
        if b == 0:
            # escape: 0 followed by a byte means literal 0? In Symbian
            # bytepair, 0x00 is a literal zero marker; the table maps pairs.
            pass
        if b < pairs and (b + 1) * 2 <= len(table):
            lo, hi = table[b * 2], table[b * 2 + 1]
            out.append(lo)
            if len(out) < unpacked:
                out.append(hi)
        else:
            out.append(b)
    return bytes(out[:unpacked])


def parse(path):
    with open(path, "rb") as fh:
        data = fh.read()

    if len(data) < 124:
        raise E32Error(f"file too small for E32 header ({len(data)} bytes)")

    h = {}
    for name, off, code in HEADER_FIELDS:
        h[name] = struct.unpack_from("<" + code, data, off)[0]

    if h["signature"] != b"EPOC":
        raise E32Error(f"bad signature {h['signature']!r}, expected b'EPOC'")

    flags = h["flags"]
    is_v = (flags & 0x0F000000) != 0
    h["is_v"] = is_v
    if is_v and len(data) >= 156:
        for name, off, code in V_FIELDS:
            h[name] = struct.unpack_from("<" + code, data, off)[0]

    # Decompress the payload if needed.
    comp = h["compression_type"]
    payload = data
    if comp != COMPRESSION_NONE:
        # The header is stored uncompressed; everything after it is the
        # compressed payload.
        if comp == COMPRESSION_DEFLATE:
            try:
                payload = zlib.decompress(data[156 if is_v else 124:])
            except zlib.error:
                payload = zlib.decompress(data[156 if is_v else 124:], -15)
        elif comp == COMPRESSION_BYTEPAIR:
            start = 156 if is_v else 124
            payload = bytepair_decompress(data[start:], h.get("uncompressed_size", 0))
        else:
            raise E32Error(f"unknown compression type 0x{comp:08X}")

    h["file_size"] = len(data)
    h["payload_size"] = len(payload)
    h["payload"] = payload
    return h


def parse_imports(h):
    """Return list of (dll_name, [(ordinal, iat_offset), ...]).

    Layout (verified against Bounce3D.exe): the import section holds, for
    each DLL, a {name_offset, count} header immediately followed by `count`
    IAT slot offsets. The ordinal itself lives in the IAT slot in the code
    section: each 8-byte entry is [ordinal:u32][loader placeholder:u32].
    """
    payload = h["payload"]
    base = h["import_offset"]
    count = h["dll_ref_count"]
    if not count or base + 4 > len(payload):
        return []
    total_size = struct.unpack_from("<I", payload, base)[0]
    pos = base + 4
    dlls = []
    for _ in range(count):
        if pos + 8 > len(payload):
            break
        dll_name_off, num_imports = struct.unpack_from("<II", payload, pos)
        pos += 8
        if pos + num_imports * 4 > len(payload):
            num_imports = max(0, (len(payload) - pos) // 4)
        slots = []
        for i in range(num_imports):
            iat_off = struct.unpack_from("<I", payload, pos + i * 4)[0]
            slots.append(iat_off)
        pos += num_imports * 4

        # Resolve the DLL name (Symbian mangled TFileName form).
        name_pos = base + dll_name_off
        if name_pos >= len(payload):
            dlls.append((f"<bad name offset 0x{dll_name_off:x}>", []))
            continue
        end = payload.find(b"\x00", name_pos)
        if end < 0:
            end = len(payload)
        raw_name = payload[name_pos:end]
        dlls.append((raw_name.decode("ascii", "replace"), slots))
    return dlls, total_size


def read_ordinals(h, iat_off):
    """Read the import ordinal stored in the IAT slot at code_base+iat_off."""
    payload = h["payload"]
    p = h["code_offset"] + iat_off
    if p + 4 > len(payload):
        return None
    return struct.unpack_from("<I", payload, p)[0]


def parse_exports(h):
    payload = h["payload"]
    base = h["export_offset"]
    n = h["export_count"]
    out = []
    for i in range(n):
        p = base + i * 4
        if p + 4 > len(payload):
            break
        out.append(struct.unpack_from("<I", payload, p)[0])
    return out


def describe(path):
    h = parse(path)
    kind = {UID1_EXE: "EXE", UID1_DLL: "DLL", UID1_APP: "APP"}.get(
        h["uid1"], f"0x{h['uid1']:08X}")
    comp = {COMPRESSION_NONE: "none", COMPRESSION_DEFLATE: "deflate",
            COMPRESSION_BYTEPAIR: "bytepair"}.get(
        h["compression_type"], f"0x{h['compression_type']:08X}")
    flags = h["flags"]
    print(f"file            : {path}")
    print(f"type            : {kind}  (uid1=0x{h['uid1']:08X})")
    print(f"app uid         : 0x{h['uid3']:08X}")
    print(f"cpu             : {CPU_NAMES.get(h['cpu_identifier'], hex(h['cpu_identifier']))}"
          f"  (0x{h['cpu_identifier']:04X})")
    print(f"compression     : {comp}")
    print(f"header format   : {'V (extended)' if h['is_v'] else 'base'}")
    print(f"flags           : 0x{flags:08X}  dll={bool(flags & 1)} "
          f"abi={(flags >> 3) & 3} debug={bool(flags & 0x100)}")
    print(f"code_base       : 0x{h['code_base']:08X}  entry=0x{h['entry_point']:08X} "
          f"(+0x{h['entry_point']:X})")
    print(f"data_base       : 0x{h['data_base']:08X}")
    print(f"code size       : {h['code_size']}  text_size={h['text_size']}")
    print(f"data size       : {h['data_size']}  bss={h['bss_size']}")
    print(f"stack/heap      : stack={h['stack_size']} heap={h['heap_size_min']}..{h['heap_size_max']}")
    print(f"file offsets    : code=0x{h['code_offset']:X} data=0x{h['data_offset']:X} "
          f"import=0x{h['import_offset']:X} export=0x{h['export_offset']:X}")
    print(f"relocs          : code=0x{h['code_reloc_offset']:X} data=0x{h['data_reloc_offset']:X}")
    print(f"priority        : {h['priority']}")
    print(f"file size       : {h['file_size']}  payload={h['payload_size']}")
    if h["is_v"]:
        print(f"uncompressed sz : {h.get('uncompressed_size')}")
        print(f"secure/vendor id: {h.get('secure_id')}/{h.get('vendor_id')}")
    print()

    imports, imp_size = parse_imports(h)
    if imports:
        total = sum(len(o) for _, o in imports)
        print(f"imports: {len(imports)} DLLs, {total} functions "
              f"(section {imp_size} bytes)")
        for dll, slots in imports:
            ords = [read_ordinals(h, s) for s in slots]
            ords = [o for o in ords if o is not None]
            preview = ", ".join(str(o) for o in ords[:10])
            more = " ..." if len(ords) > 10 else ""
            print(f"  {dll:<38} {len(slots):>4}  [{preview}{more}]")
    exports = parse_exports(h)
    if exports:
        print(f"exports: {len(exports)}")
    return h


if __name__ == "__main__":
    for p in sys.argv[1:]:
        describe(p)
        print("-" * 70)
