#!/usr/bin/env python3
"""
Recover C++ class structure from ARM Itanium ABI RTTI in a Symbian E32Image.

The Itanium/ARM C++ ABI lays out:
  typeinfo   = { const void *vtable; const char *name; }
  vtable     = { int32 offset_to_top; const typeinfo *type; fnptr func[]; }

So: find mangled class-name strings ("<len><Name>"), find the pointer to
each (that is typeinfo+4), then find the pointer to the typeinfo (that is
vtable+4), then the virtual functions start at vtable+8.

Outputs a JSON map of function address -> "Class::vfunc_N".
"""
import json
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e32parse as E


def main(src, out_json):
    h = E.parse(src)
    payload = h["payload"]
    code_base = h["code_base"]
    code_size = h["code_size"]
    code_off = h["code_offset"]

    # ---- 1. find mangled class-name strings in the read-only data ----
    # Itanium typeinfo names look like "9BounceApp", "15AudioManagerNGI".
    name_re = re.compile(rb"(\d{1,3})([A-Za-z_][A-Za-z0-9_]{2,60})")
    typeinfo_by_addr = {}   # typeinfo address -> class name
    names = {}

    for m in name_re.finditer(payload):
        ln = int(m.group(1))
        nm = m.group(2)
        if len(nm) != ln:
            continue
        # must be a plausible class name, and must be followed by a NUL
        end = m.end()
        if end < len(payload) and payload[end] != 0:
            continue
        # The typeinfo name pointer points at the START of the whole
        # mangled name (length prefix included), so key on m.start().
        names[m.start()] = nm.decode("ascii")

    print(f"candidate mangled class names: {len(names)}")

    # ---- 2. find typeinfo structs: a pointer to a name string ----
    # A typeinfo is 8 bytes: {vtable_ptr, name_ptr}. name_ptr points at
    # the name string; the typeinfo address is name_ptr_addr - 4.
    string_addr = {}
    for off, nm in names.items():
        if off >= code_off and off < code_off + code_size:
            addr = code_base + (off - code_off)
        elif off >= h["data_offset"] and off < h["data_offset"] + h["data_size"]:
            addr = h["data_base"] + (off - h["data_offset"])
        else:
            continue
        string_addr[addr] = nm

    # scan all pointer-sized words in the payload for pointers to names
    for off in range(0, len(payload) - 4, 4):
        v = struct.unpack_from("<I", payload, off)[0]
        if v in string_addr:
            # v is the value of a word at 'off'; that word is the name_ptr
            # field of a typeinfo, so typeinfo = word_addr - 4
            word_addr = payload_addr(h, off)
            if word_addr is None:
                continue
            ti = word_addr - 4
            ti_off = addr_to_off(h, ti)
            if ti_off is None or ti_off + 8 > len(payload):
                continue
            # typeinfo = { vptr, name_ptr }; the name_ptr must be our name
            np = struct.unpack_from("<I", payload, ti_off + 4)[0]
            if np != v:
                continue
            vptr = struct.unpack_from("<I", payload, ti_off)[0]
            if vptr == 0:
                continue
            typeinfo_by_addr[ti] = string_addr[v]

    print(f"typeinfo records recovered: {len(typeinfo_by_addr)}")

    # ---- 3. find vtables: a pointer to a typeinfo address ----
    ti_addrs = set(typeinfo_by_addr)
    vtables = {}
    for off in range(0, len(payload) - 4, 4):
        v = struct.unpack_from("<I", payload, off)[0]
        if v in ti_addrs:
            word_addr = payload_addr(h, off)
            vt = word_addr - 4          # vtable+4 holds the typeinfo pointer
            vtables.setdefault(vt, typeinfo_by_addr[v])

    print(f"vtables recovered: {len(vtables)}")

    # ---- 4. walk vtable entries ----
    renames = {}
    vtable_report = {}
    for vt, cls in sorted(vtables.items()):
        vt_off = addr_to_off(h, vt)
        if vt_off is None:
            continue
        oot = struct.unpack_from("<i", payload, vt_off)[0]
        entries = []
        i = 0
        p = vt_off + 8
        while p + 4 <= len(payload):
            fn = struct.unpack_from("<I", payload, p)[0]
            if fn == 0:
                break
            # function address should be inside the code section
            if not (code_base <= fn < code_base + code_size):
                break
            entries.append(fn)
            p += 4
            i += 1
            if i > 256:
                break
        if not entries:
            continue
        vtable_report[cls] = {
            "vtable_addr": vt,
            "offset_to_top": oot,
            "count": len(entries),
            "functions": [hex(e) for e in entries],
        }
        for idx, fn in enumerate(entries):
            # first vtable slot of a class is usually the destructor pair
            name = f"{cls}::vfunc_{idx}"
            if fn not in renames:
                renames[fn] = name

    print(f"functions named from vtables: {len(renames)}")

    classes = sorted(set(typeinfo_by_addr.values()))
    with open(out_json, "w") as fh:
        json.dump({
            "renames": {hex(k): v for k, v in renames.items()},
            "classes": classes,
            "vtables": vtable_report,
        }, fh, indent=1)
    print(f"wrote {out_json}")
    print("\nclasses found:")
    for c in classes:
        print("  ", c)


def payload_addr(h, off):
    """Convert a payload offset to a virtual address."""
    if off >= h["code_offset"] and off < h["code_offset"] + h["code_size"]:
        return h["code_base"] + (off - h["code_offset"])
    if off >= h["data_offset"] and off < h["data_offset"] + h["data_size"]:
        return h["data_base"] + (off - h["data_offset"])
    return None


def addr_to_off(h, addr):
    if h["code_base"] <= addr < h["code_base"] + h["code_size"]:
        return h["code_offset"] + (addr - h["code_base"])
    if h["data_base"] <= addr < h["data_base"] + h["data_size"]:
        return h["data_offset"] + (addr - h["data_base"])
    return None


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
