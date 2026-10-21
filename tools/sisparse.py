#!/usr/bin/env python3
"""
Symbian SIS v9.x (SISX) parser.

Implements the TLV field encoding, SISArray, SISCompressed (zlib deflate),
SISController / SISInfo / SISInstallBlock / SISFileDescription, and the
SISData -> DataUnit -> FileData storage chain, including the N-Gage
variant that nests arrays inside arrays.

Reference: Symbian OS v9.x SIS File Format Specification.
"""
import struct
import sys
import zlib

# SISFieldType IDs
T_INVALID = 0
T_STRING = 1
T_ARRAY = 2
T_COMPRESSED = 3
T_VERSION = 4
T_VERSION_RANGE = 5
T_DATE = 6
T_TIME = 7
T_DATETIME = 8
T_UID = 9
T_LANGUAGE = 11
T_CONTENTS = 12
T_CONTROLLER = 13
T_INFO = 14
T_SUPPORTED_LANGUAGES = 15
T_SUPPORTED_OPTIONS = 16
T_PREREQUISITES = 17
T_DEPENDENCY = 18
T_PROPERTIES = 19
T_PROPERTY = 20
T_SIGNATURES = 21
T_CERTIFICATE_CHAIN = 22
T_LOGO = 23
T_FILE_DESCRIPTION = 24
T_HASH = 25
T_IF = 26
T_ELSE_IF = 27
T_INSTALL_BLOCK = 28
T_EXPRESSION = 29
T_DATA = 30
T_DATA_UNIT = 31
T_FILE_DATA = 32
T_SUPPORTED_OPTION = 33
T_CONTROLLER_CHECKSUM = 34
T_DATA_CHECKSUM = 35
T_SIGNATURE = 36
T_BLOB = 37
T_SIGNATURE_ALGORITHM = 38
T_SIGNATURE_CERTIFICATE_CHAIN = 39
T_DATA_INDEX = 40
T_CAPABILITIES = 41

TYPE_NAMES = {
    T_STRING: "SISString", T_ARRAY: "SISArray", T_COMPRESSED: "SISCompressed",
    T_VERSION: "SISVersion", T_DATE: "SISDate", T_TIME: "SISTime",
    T_DATETIME: "SISDateTime", T_UID: "SISUid", T_CONTENTS: "SISContents",
    T_CONTROLLER: "SISController", T_INFO: "SISInfo",
    T_SUPPORTED_LANGUAGES: "SISSupportedLanguages",
    T_SUPPORTED_OPTIONS: "SISSupportedOptions",
    T_PREREQUISITES: "SISPrerequisites", T_PROPERTIES: "SISProperties",
    T_LOGO: "SISLogo", T_FILE_DESCRIPTION: "SISFileDescription",
    T_HASH: "SISHash", T_INSTALL_BLOCK: "SISInstallBlock", T_DATA: "SISData",
    T_DATA_UNIT: "SISDataUnit", T_FILE_DATA: "SISFileData",
    T_CONTROLLER_CHECKSUM: "SISControllerChecksum",
    T_DATA_CHECKSUM: "SISDataChecksum", T_BLOB: "SISBlob",
    T_DATA_INDEX: "SISDataIndex", T_CAPABILITIES: "SISCapabilities",
    T_DEPENDENCY: "SISDependency", T_EXPRESSION: "SISExpression",
    T_IF: "SISIf", T_ELSE_IF: "SISElseIf", T_PROPERTY: "SISProperty",
    T_SUPPORTED_OPTION: "SISSupportedOption",
    T_SIGNATURE: "SISSignature",
    T_SIGNATURE_CERTIFICATE_CHAIN: "SISSignatureCertificateChain",
    T_CERTIFICATE_CHAIN: "SISCertificateChain",
    T_SIGNATURE_ALGORITHM: "SISSignatureAlgorithm",
    T_VERSION_RANGE: "SISVersionRange", T_LANGUAGE: "SISLanguage",
    T_SIGNATURES: "SISSignatures",
}


class SisError(Exception):
    pass


def pad4(n):
    return (4 - (n % 4)) % 4


class Reader:
    """Cursor over a bytes buffer with 4-byte-aligned TLV reads."""

    def __init__(self, data, pos=0, end=None):
        self.data = data
        self.pos = pos
        self.end = len(data) if end is None else end

    def remaining(self):
        return self.end - self.pos

    def u32(self):
        if self.pos + 4 > self.end:
            raise SisError(f"u32 read past end at 0x{self.pos:x}")
        v = struct.unpack_from("<I", self.data, self.pos)[0]
        self.pos += 4
        return v

    def u64(self):
        if self.pos + 8 > self.end:
            raise SisError(f"u64 read past end at 0x{self.pos:x}")
        v = struct.unpack_from("<Q", self.data, self.pos)[0]
        self.pos += 8
        return v

    def u16(self):
        if self.pos + 2 > self.end:
            raise SisError(f"u16 read past end at 0x{self.pos:x}")
        v = struct.unpack_from("<H", self.data, self.pos)[0]
        self.pos += 2
        return v

    def bytes(self, n):
        if self.pos + n > self.end:
            raise SisError(f"read of {n} past end at 0x{self.pos:x}")
        b = self.data[self.pos:self.pos + n]
        self.pos += n
        return b

    def align(self):
        self.pos += pad4(self.pos)


def read_tlv(r, expect=None):
    """Read one TLV. Returns (type, body_bytes)."""
    start = r.pos
    ftype = r.u32()
    length = r.u32()
    if expect is not None and ftype != expect:
        raise SisError(f"expected type {expect} ({TYPE_NAMES.get(expect)}) "
                       f"at 0x{start:x}, got {ftype} ({TYPE_NAMES.get(ftype)})")
    if length > r.remaining():
        raise SisError(f"TLV type {ftype} length {length} exceeds "
                       f"{r.remaining()} bytes at 0x{start:x}")
    body = r.bytes(length)
    r.align()
    return ftype, body


def decompress(body):
    """SISCompressed body -> raw bytes."""
    if len(body) < 12:
        return body
    algorithm, uncompressed_size = struct.unpack_from("<IQ", body, 0)
    payload = body[12:]
    if algorithm == 0:
        return payload
    if algorithm == 1:
        # zlib-wrapped deflate, with raw-deflate fallback
        for wbits in (15, -15):
            try:
                out = zlib.decompress(payload, wbits)
                return out
            except zlib.error:
                continue
        raise SisError("deflate stream could not be decompressed")
    raise SisError(f"unknown compression algorithm {algorithm}")


def parse_string(body):
    """SISString body -> python str (UTF-16LE)."""
    text = body.decode("utf-16-le", "replace")
    return text.rstrip("\x00")


def read_string_field(r):
    ftype, body = read_tlv(r, T_STRING)
    return parse_string(body)


def read_u32_field(r):
    ftype, body = read_tlv(r, T_UID)
    return struct.unpack_from("<I", body, 0)[0]


def parse_array(body, element_type, depth=0):
    """SISArray body -> list of element bodies.

    N-Gage nests arrays inside arrays; unwrap recursively.
    """
    if depth > 8:
        raise SisError("array nesting too deep")
    r = Reader(body)
    etype = r.u32()
    elements = []
    while r.remaining() >= 4:
        elen = r.u32()
        if elen > r.remaining():
            break
        el = r.bytes(elen)
        r.align()
        if etype == T_ARRAY:
            # nested array: recurse and flatten
            elements.extend(parse_array(el, element_type, depth + 1))
        else:
            elements.append((etype, el))
    return elements


def parse_file_description(body):
    """SISFileDescription element body -> dict."""
    r = Reader(body)
    target = read_string_field(r)
    mime = read_string_field(r)
    # Optional SISCapabilities may sit between the mime type and the hash.
    capabilities = None
    hash_algo = None
    while True:
        peek = struct.unpack_from("<I", r.data, r.pos)[0] if r.remaining() >= 4 else None
        if peek == T_CAPABILITIES:
            ftype, cap_body = read_tlv(r, T_CAPABILITIES)
            capabilities = cap_body
        elif peek == T_HASH:
            ftype, hash_body = read_tlv(r, T_HASH)
            if len(hash_body) >= 4:
                hash_algo = struct.unpack_from("<I", hash_body, 0)[0]
        else:
            break
    operation = r.u32()
    operation_options = r.u32()
    length_compressed = r.u64()
    uncompressed_length = r.u64()
    file_index = r.u32()
    return {
        "target": target,
        "mime": mime,
        "capabilities": capabilities,
        "hash_algo": hash_algo,
        "operation": operation,
        "operation_options": operation_options,
        "length_compressed": length_compressed,
        "uncompressed_length": uncompressed_length,
        "file_index": file_index,
    }


def parse_info(body):
    r = Reader(body)
    out = {}
    ftype, b = read_tlv(r, T_UID)
    out["uid"] = struct.unpack_from("<I", b, 0)[0]
    out["vendor"] = read_string_field(r)
    ftype, b = read_tlv(r, T_ARRAY)
    out["names"] = [parse_string(el) for _, el in parse_array(b, T_STRING)]
    try:
        ftype, b = read_tlv(r, T_ARRAY)
        out["vendor_names"] = [parse_string(el) for _, el in parse_array(b, T_STRING)]
    except SisError:
        out["vendor_names"] = []
    ftype, b = read_tlv(r, T_VERSION)
    out["version"] = struct.unpack_from("<III", b, 0)
    try:
        ftype, b = read_tlv(r, T_DATETIME)
        dr = Reader(b)
        ftype, db = read_tlv(dr, T_DATE)
        year, month, day = struct.unpack_from("<HBB", db, 0)
        ftype, tb = read_tlv(dr, T_TIME)
        hour, minute, second = struct.unpack_from("<BBB", tb, 0)
        out["created"] = f"{year:04d}-{month:02d}-{day:02d} {hour:02d}:{minute:02d}:{second:02d}"
    except SisError:
        out["created"] = None
    if r.remaining() >= 2:
        out["install_type"] = r.bytes(1)[0]
        out["install_flags"] = r.bytes(1)[0]
    return out


def parse_install_block(body):
    """SISInstallBlock body -> (files, embedded_count)."""
    r = Reader(body)
    ftype, files_body = read_tlv(r, T_ARRAY)
    files = [parse_file_description(el)
             for et, el in parse_array(files_body, T_FILE_DESCRIPTION)
             if et == T_FILE_DESCRIPTION]
    embedded = []
    try:
        ftype, emb_body = read_tlv(r, T_ARRAY)
        embedded = list(parse_array(emb_body, T_CONTROLLER))
    except SisError:
        pass
    return files, embedded


def parse_controller(body):
    """SISController body -> dict with info, files, data_index."""
    r = Reader(body)
    out = {"info": None, "files": [], "embedded": []}
    while r.remaining() >= 8:
        start = r.pos
        try:
            ftype, fbody = read_tlv(r)
        except SisError:
            break
        if ftype == T_INFO:
            out["info"] = parse_info(fbody)
        elif ftype == T_INSTALL_BLOCK:
            files, embedded = parse_install_block(fbody)
            out["files"] = files
            out["embedded"] = embedded
        elif ftype == T_DATA_INDEX:
            out["data_index"] = struct.unpack_from("<I", fbody, 0)[0]
        elif ftype == T_CONTROLLER:
            # embedded controller: parse and merge
            try:
                sub = parse_controller(fbody)
                out["files"].extend(sub["files"])
                out["embedded"].extend(sub["embedded"])
            except SisError:
                pass
    return out


def parse_data_units(data_body):
    """SISData body -> list of data units, each a list of raw file payloads."""
    r = Reader(data_body)
    ftype, arr_body = read_tlv(r, T_ARRAY)
    units = []
    for et, el in parse_array(arr_body, T_DATA_UNIT):
        ur = Reader(el)
        # DataUnit body is an array of FileData
        ftype2, files_body = read_tlv(ur, T_ARRAY)
        payloads = []
        for et2, el2 in parse_array(files_body, T_FILE_DATA):
            fr = Reader(el2)
            ftype3, comp = read_tlv(fr, T_COMPRESSED)
            payloads.append(decompress(comp))
        units.append(payloads)
    return units


def parse_sis(path):
    with open(path, "rb") as fh:
        data = fh.read()

    uid1, uid2, uid3, uid_cksum = struct.unpack_from("<IIII", data, 0)
    if uid1 != 0x10201A7A:
        raise SisError(f"not a SISX file: uid1=0x{uid1:08X}")

    r = Reader(data, pos=16)
    ftype, contents_body = read_tlv(r, T_CONTENTS)

    cr = Reader(contents_body)
    controller_bytes = None
    data_body = None
    controller_crc = None
    data_crc = None
    while cr.remaining() >= 8:
        try:
            t, b = read_tlv(cr)
        except SisError:
            break
        if t == T_CONTROLLER_CHECKSUM:
            controller_crc = struct.unpack_from("<H", b, 0)[0]
        elif t == T_DATA_CHECKSUM:
            data_crc = struct.unpack_from("<H", b, 0)[0]
        elif t == T_COMPRESSED:
            controller_bytes = decompress(b)
        elif t == T_DATA:
            data_body = b

    if controller_bytes is None:
        raise SisError("no SISController found")

    # The decompressed controller payload is itself a SISController TLV whose
    # body holds the controller's child fields.
    cr2 = Reader(controller_bytes)
    ftype, ctrl_body = read_tlv(cr2, T_CONTROLLER)

    controller = parse_controller(ctrl_body)
    units = parse_data_units(data_body) if data_body else []

    return {
        "package_uid": uid3,
        "uid_checksum": uid_cksum,
        "controller_crc": controller_crc,
        "data_crc": data_crc,
        "controller": controller,
        "data_units": units,
    }


def main():
    path = sys.argv[1]
    outdir = sys.argv[2] if len(sys.argv) > 2 else None
    sis = parse_sis(path)
    info = sis["controller"]["info"] or {}
    print(f"package UID : 0x{sis['package_uid']:08X}")
    print(f"vendor      : {info.get('vendor')}")
    print(f"names       : {info.get('names')}")
    print(f"version     : {info.get('version')}")
    print(f"created     : {info.get('created')}")
    print(f"crc ctrl/data: 0x{sis['controller_crc']:04X} / 0x{sis['data_crc']:04X}")
    print(f"data units  : {len(sis['data_units'])}")
    print()
    files = sis["controller"]["files"]
    print(f"{'idx':>3} {'op':>3} {'raw':>9} {'comp':>9}  target")
    for i, f in enumerate(files):
        print(f"{f['file_index']:>3} {f['operation']:>3} "
              f"{f['uncompressed_length']:>9} {f['length_compressed']:>9}  {f['target']}")

    if outdir:
        import os
        os.makedirs(outdir, exist_ok=True)
        # file_index is relative to the controller's data unit, selected by
        # the controller's data_index field.
        unit_idx = sis["controller"].get("data_index", 0)
        if unit_idx >= len(sis["data_units"]):
            print(f"warning: data_index {unit_idx} out of range "
                  f"({len(sis['data_units'])} units)")
            unit_idx = 0
        payloads = sis["data_units"][unit_idx] if sis["data_units"] else []
        for f in files:
            idx = f["file_index"]
            if idx >= len(payloads):
                print(f"warning: file_index {idx} out of range "
                      f"({len(payloads)} payloads)")
                continue
            base = f["target"].replace("\\", "/").lstrip("/")
            base = base.replace(":", "_").replace("!", "_")
            flat = os.path.join(outdir, os.path.basename(base) or f"file_{idx}")
            with open(flat, "wb") as out:
                out.write(payloads[idx])
            print(f"extracted {flat} ({len(payloads[idx])} bytes)")


if __name__ == "__main__":
    main()
