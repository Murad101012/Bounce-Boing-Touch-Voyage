#!/usr/bin/env python3
"""
Emit the port's global data.

The corpus refers to the original image's globals by name: DAT_xxxxxxxx
for the words Ghidra could not name, and PTR_xxx for the vtables.  The
port compiles the corpus from source, so those names need real
definitions.

  * PTR_xxx is a vtable.  The original table holds addresses in the
    original image; the port's table must hold the port's own function
    addresses, or every virtual call jumps into nowhere.

  * DAT_xxxxxxxx inside the text section is a data blob the code
    section holds - a string, a jump table, a pointer array.  The corpus
    only ever takes its address, so the port needs those bytes at the
    original offset, with the original image's addresses inside them
    rewritten to the port's.

  * DAT_xxxxxxxx inside the data section is one of the game's own
    variables and keeps its initial value.

The text section's data is copied into one array, so the port's copy
holds the original bytes and the words inside it are fixed up in place.
"""
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e32parse as E

# Function pointer tables the automatic scan cannot see because the
# target functions are too small for the decompiler corpus.
MANUAL_TEXT_PATCHES = {
    0x000f06c4: "FUN_0005a370",
    0x000f06c8: "FUN_0005a374",
    # BounceApp's vtable at 0xf0894; the automatic scanner stops at
    # 0x1a984, a slot whose target is not in the corpus.
    0x000f0894: "BounceApp__vfunc_0",
    0x000f0898: "port_unresolved_vfunc",
    0x000f089c: "BounceApp__vfunc_2",
    0x000f08a0: "port_unresolved_vfunc",
    0x000f08a4: "port_unresolved_vfunc",
    0x000f08a8: "BounceApp__vfunc_5",
    0x000f08ac: "port_unresolved_vfunc",
    0x000f08b0: "BounceApp__vfunc_7",
    0x000f08b4: "port_unresolved_vfunc",
    # Resources::vfunc_28: get resource by index (raw 0x4f884).  The
    # automatic scanner stopped before this slot because the corpus has
    # no function at 0x4f884.
    0x000f09f8: "Resources__vfunc_28",
    # Scene object vtable at 0xf1300; the scanner stops at slot 1
    # because 0x91150 is a deleting destructor the corpus lacks.
    0x000f1300: "thunk_FUN_0006baec",
    0x000f1304: "Scene__deleting_dtor",
    0x000f1308: "thunk_FUN_0006ce48",
    0x000f130c: "thunk_FUN_0006ce70",
    0x000f1310: "MemoryStream__vfunc_4",
    0x000f1314: "FUN_0006ceb0",
    0x000f1318: "FUN_0006bb78",
    0x000f131c: "FUN_0006bcc8",
    0x000f1320: "Scene__read_bool",
    0x000f1324: "FUN_0006bd58",
    0x000f1328: "FUN_0006bd98",
    0x000f132c: "FUN_0006bf2c",
    0x000f1330: "Scene__read_u32be",
    0x000f1334: "Scene__read_u32be",
    0x000f1338: "FUN_0006c19c",
    0x000f133c: "FUN_0006c26c",
}
MANUAL_TEXT_DECLS = (
    "void FUN_0005a370(void);",
    "void *FUN_0005a374(void *);",
    "void Scene__deleting_dtor(void *);",
    "void *MemoryStream__vfunc_4(void *);",
    "int Scene__read_bool(void *);",
    "unsigned int Scene__read_u32be(void *);",
    "void *port_loading_screen_init(void *, void *);",
    "void *port_attraction_scene_set_app(void *, void *);",
    "void *port_loading_screen_noop(void *);",
)

# A code-section table the automatic scanner stops early on because a
# slot names a function the corpus does not contain.
# Tiny vtable accessors the decompiler skipped because they are too
# small for the corpus.  Emitted into globals.c so the table can point
# at them directly.
MANUAL_VTABLE_FUNCS = {
    "FileReader__vfunc_5": (
        "int *FileReader__vfunc_5(int *out, int *self)",
        "return FUN_00064fcc(out, self + 8);",
    ),
    "IResources__vfunc_21": (
        "void *IResources__vfunc_21(void *self, int index)",
        "if (index < 0 || index >= *(int *)((char *)self + 0x94)) "
        "return (char *)self + 0xa0;\n"
        "    {\n"
        "        void *d = ((void **)*(void **)((char *)self + 0x90))[index];\n"
        "        return d ? d : (char *)self + 0xa0;\n"
        "    }",
    ),
    "IResources__vfunc_37": (
        "void *IResources__vfunc_37(void *self)",
        "return (char *)self + 0x38;",
    ),
    "IResources__vfunc_38": (
        "void *IResources__vfunc_38(void *self)",
        "return (char *)self + 0x44;",
    ),
    "Resource__load_shader": (
        "void *Resource__load_shader(void *self, void *name, void *flags)",
        "void *inner = *(void **)((char *)self + 0xc);\n"
        "    void *vt = *(void **)inner;\n"
        "    return ((void *(*)(void *, void *, void *))"
        "(*(void **)((char *)vt + 8)))(inner, name, flags);",
    ),
    "Resource__load_texture": (
        "void *Resource__load_texture(void *self, void *path)",
        "void *inner = *(void **)((char *)self + 0xc);\n"
        "    void *vt = *(void **)inner;\n"
        "    return ((void *(*)(void *, void *))"
        "(*(void **)((char *)vt + 0x20)))(inner, path);",
    ),
    "ShaderTemplate__vfunc_29": (
        "void *ShaderTemplate__vfunc_29(void *self)",
        "return (char *)self + 0x44;",
    ),
    "ShaderTemplate__vfunc_30": (
        "void *ShaderTemplate__vfunc_30(void *self)",
        "return *(void **)(*(char **)((char *)self + 0x10) + 0xc);",
    ),
    "Resources__vfunc_28": (
        "void *Resources__vfunc_28(void *self, int index)",
        "if (index < 0 || index >= *(int *)((char *)self + 0x54)) return 0;\n"
        "    return ((void **)*(void **)((char *)self + 0x50))[index];",
    ),
    "Scene__get_platform": (
        "int Scene__get_platform(void *self)",
        "(void)self;\n    return 4;",
    ),
    "Mesh__get_format": (
        "void *Mesh__get_format(void *self)",
        "return (char *)self + 0x68;",
    ),
    "Mesh__get_index_layout": (
        "void Mesh__get_index_layout(void *self, int *count, int *type)",
        "*count = *(int *)((char *)self + 0x98);\n"
        "    *type = 2;",
    ),
    "Mesh__get_field_4c": (
        "int Mesh__get_field_4c(void *self)",
        "return *(int *)((char *)self + 0x4c);",
    ),
    "Mesh__get_field_50": (
        "int Mesh__get_field_50(void *self)",
        "return *(int *)((char *)self + 0x50);",
    ),
    "Mesh__get_field_54": (
        "int Mesh__get_field_54(void *self)",
        "return *(int *)((char *)self + 0x54);",
    ),
    "Mesh__get_field_58": (
        "int Mesh__get_field_58(void *self)",
        "return *(int *)((char *)self + 0x58);",
    ),
    "Mesh__get_field_5c": (
        "int Mesh__get_field_5c(void *self)",
        "return *(int *)((char *)self + 0x5c);",
    ),
    "Mesh__get_field_60": (
        "int Mesh__get_field_60(void *self)",
        "return *(int *)((char *)self + 0x60);",
    ),
    "Mesh__get_field_64": (
        "int Mesh__get_field_64(void *self)",
        "return *(int *)((char *)self + 0x64);",
    ),
    "Mesh__get_field_70": (
        "int Mesh__get_field_70(void *self)",
        "return *(unsigned char *)((char *)self + 0x70);",
    ),
    "Mesh__get_field_80": (
        "int Mesh__get_field_80(void *self)",
        "return *(int *)((char *)self + 0x80);",
    ),
    "Mesh__get_field_a0": (
        "int Mesh__get_field_a0(void *self)",
        "return *(int *)((char *)self + 0xa0);",
    ),
    "Mesh__get_field_1c": (
        "void *Mesh__get_field_1c(void *self)",
        "return (char *)self + 0x1c;",
    ),
    "Mesh__get_field_c": (
        "void *Mesh__get_field_c(void *self)",
        "return (char *)self + 0xc;",
    ),
    "Mesh__get_field_2c": (
        "void *Mesh__get_field_2c(void *self)",
        "return (char *)self + 0x2c;",
    ),
    "Mesh__get_field_38": (
        "void *Mesh__get_field_38(void *self)",
        "return (char *)self + 0x38;",
    ),
    "Mesh__get_field_44": (
        "int Mesh__get_field_44(void *self)",
        "return *(int *)((char *)self + 0x44);",
    ),
    "Scene__deleting_dtor": (
        "void Scene__deleting_dtor(void *self)",
        "if (self) { FUN_0006baec(self); free(self); }",
    ),
    "MemoryStream__vfunc_4": (
        "void *MemoryStream__vfunc_4(void *self)",
        "void *inner = *(void **)((char *)self + 8);\n"
        "    void *vt = *(void **)inner;\n"
        "    return ((void *(*)(void *))(*(void **)((char *)vt + 0x10)))"
        "(inner);",
    ),
    "Scene__read_bool": (
        "int Scene__read_bool(void *self)",
        "unsigned char b = 0;\n"
        "    void *vt = *(void **)self;\n"
        "    ((void (*)(void *, void *, int))(*(void **)((char *)vt + 0x18)))"
        "(self, &b, 1);\n"
        "    return b;",
    ),
    "Scene__read_u32be": (
        "unsigned int Scene__read_u32be(void *self)",
        "unsigned int v = 0;\n"
        "    void *vt = *(void **)self;\n"
        "    ((void (*)(void *, void *, int))(*(void **)((char *)vt + 0x18)))"
        "(self, &v, 4);\n"
        "    return (v >> 24) | ((v >> 8) & 0xff00) |"
        " ((v & 0xff00) << 8) | (v << 24);",
    ),
}

VTABLE_SLOT_OVERRIDES = {
    ("PTR_FUN_000f1420", 2): "Resource__load_shader",
    ("PTR_FUN_000f1420", 3): "Resource__load_texture",
    ("PTR_FUN_000f0df4", 29): "ShaderTemplate__vfunc_29",
    ("PTR_FUN_000f0df4", 30): "ShaderTemplate__vfunc_30",
    ("PTR_FUN_000f0c1c", 26): "Scene__get_platform",
    ("PTR_FUN_000f0ce8", 27): "Mesh__get_index_layout",
    ("PTR_FUN_000f0ce8", 33): "Mesh__get_field_58",
    ("PTR_FUN_000f0ce8", 34): "Mesh__get_field_5c",
    ("PTR_FUN_000f0ce8", 35): "Mesh__get_field_60",
    ("PTR_FUN_000f0ce8", 36): "Mesh__get_field_64",
    ("PTR_FUN_000f0ce8", 37): "Mesh__get_field_4c",
    ("PTR_FUN_000f0ce8", 38): "Mesh__get_field_a0",
    ("PTR_FUN_000f0ce8", 39): "Mesh__get_field_70",
    ("PTR_FUN_000f0ce8", 40): "Mesh__get_field_80",
    ("PTR_FUN_000f0ce8", 41): "Mesh__get_field_50",
    ("PTR_FUN_000f0ce8", 42): "Mesh__get_field_54",
    ("PTR_FUN_000f0ce8", 43): "Mesh__get_format",
    ("PTR_FUN_000f0ce8", 54): "Mesh__get_field_1c",
    ("PTR_FUN_000f0ce8", 55): "Mesh__get_field_c",
    ("PTR_FUN_000f0ce8", 56): "Mesh__get_field_2c",
    ("PTR_FUN_000f0ce8", 57): "Mesh__get_field_38",
    ("PTR_FUN_000f0ce8", 58): "Mesh__get_field_44",
    ("PTR_FUN_000f115c", 5): "FileReader__vfunc_5",
    ("PTR_AttractionScene__vfunc_0_000f012c", 2): "port_attraction_scene_set_app",
    ("PTR_Resources__vfunc_0_000f0988", 21): "IResources__vfunc_21",
    ("PTR_Resources__vfunc_0_000f0988", 28): "Resources__vfunc_28",
    ("PTR_Resources__vfunc_0_000f0988", 37): "IResources__vfunc_37",
    ("PTR_Resources__vfunc_0_000f0988", 38): "IResources__vfunc_38",
}

MANUAL_VTABLES = {
    # 0xf13f0 is a class vtable the decompiler treated as a function.
    # Only the deleting destructor at +4 is reached so far; the other
    # slots are placeholders until the class methods are identified.
    "PTR_FUN_000f13f0": [
        "port_unresolved_vfunc",
        "FUN_000d0f58",
        "0",
    ],
    "PTR_LoadingScreenScene__vfunc_0_000f0460": [
        "LoadingScreenScene__vfunc_0",
        "LoadingScreenScene__vfunc_1",
        "port_loading_screen_init",
        "LoadingScreenScene__vfunc_3",
        "LoadingScreenScene__vfunc_4",
        "LoadingScreenScene__vfunc_5",
        "LoadingScreenScene__vfunc_6",
        "port_loading_screen_noop",
        "port_loading_screen_noop",
    ],
}


def load_corpus(corpus_dir):
    """Address -> the function the corpus defines there."""
    out = {}
    for f in os.listdir(corpus_dir):
        m = re.match(r"^([0-9a-f]{8})_(.+)\.c$", f)
        if m:
            out[int(m.group(1), 16)] = m.group(2)
    return out


def load_addrmap(path):
    """Address -> the port's symbol, from tools/mkaddrmap.py."""
    out = {}
    if not os.path.exists(path):
        return out
    for line in open(path):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        addr, _, sym = line.partition("\t")
        if addr and sym:
            out[int(addr, 16)] = sym
    return out


def main():
    if len(sys.argv) < 5:
        print(__doc__)
        print("usage: mkglobals.py <e32> <legacy-dir> <out.c> <out.h> "
              "[addrmap.tsv] [datatypes.h]")
        return 1
    e32_path, legacy_dir, out_c, out_h = sys.argv[1:5]

    h = E.parse(e32_path)
    code = h["payload"][h["code_offset"]:h["code_offset"] + h["code_size"]]
    data = h["payload"][h["data_offset"]:h["data_offset"] + h["data_size"]]
    cb, cs = h["code_base"], h["code_size"]
    db, ds = h["data_base"], h["data_size"]

    corpus_dir = os.path.join(legacy_dir, "Bounce3D")
    # The corpus under legacy/ may already be rewritten by fixctors (for
    # example the string-table references no longer use &TABLE).  Scan
    # the untouched decompiler output when it is supplied.
    if len(sys.argv) > 8 and os.path.isdir(sys.argv[8]):
        corpus_dir = sys.argv[8]
    elif not os.path.isdir(corpus_dir):
        corpus_dir = legacy_dir
    corpus = load_corpus(corpus_dir)
    if len(sys.argv) > 5:
        corpus.update(load_addrmap(sys.argv[5]))

    # ---- the names the corpus uses ----
    # They come from Ghidra's data type header, which lists every DAT_
    # the decompiler invented, and from the decompiled corpus itself,
    # which is where the PTR_ vtable names come from.
    dats = {}          # name -> address
    ptrs = {}          # name -> vtable address
    if len(sys.argv) > 6 and os.path.exists(sys.argv[6]):
        for line in open(sys.argv[6]):
            m = re.match(r"extern\s+(\w+)\s+(DAT_[0-9a-f]+)\s*;", line)
            if m:
                dats[m.group(2)] = int(m.group(2)[4:], 16)
    # Ghidra's data type list does not hold every name the decompiler
    # invented, so the corpus has the last word on the set.
    for f in sorted(os.listdir(corpus_dir)):
        if not f.endswith(".c"):
            continue
        text = open(os.path.join(corpus_dir, f), errors="replace").read()
        for m in re.finditer(r"\b(DAT_[0-9a-f]+)\b", text):
            name = m.group(1)
            if name not in dats:
                dats[name] = int(name[4:], 16)
    # The vtable names only appear in the corpus' code, as the address
    # of the table taken from the object.  The name ends with that
    # address.
    for d in sorted(os.listdir(corpus_dir)):
        if not d.endswith(".c"):
            continue
        text = open(os.path.join(corpus_dir, d), errors="replace").read()
        for m in re.finditer(r"&(PTR_[A-Za-z0-9_]+)", text):
            name = m.group(1)
            tail = re.search(r"_([0-9a-f]{6,8})$", name)
            if tail:
                ptrs[name] = int(tail.group(1), 16)
    # The manual tables below replace the scanner's partial version.
    for name in MANUAL_VTABLES:
        ptrs.pop(name, None)

    # A DAT_ that is not word aligned, or that has a neighbour one
    # byte away, is a byte-sized flag rather than a word.  The
    # classification matches the one in mklegacy.py: both use the
    # addresses the decompiler's own data type header lists, so the
    # two runs must see the same set.
    byte_sized = set()
    if len(sys.argv) > 7 and os.path.exists(sys.argv[7]):
        for line in open(sys.argv[7]):
            m = re.match(r"extern\s+(uint8_t|uint32_t)\s+(DAT_[0-9a-f]+)\s*;", line)
            if m and m.group(1) == "uint8_t":
                byte_sized.add(m.group(2))
    else:
        for name in list(dats):
            addr = dats[name]
            if addr % 4:
                byte_sized.add(name)
                continue
            for other in dats:
                if other != name and 0 < abs(dats[other] - addr) <= 2:
                    byte_sized.add(name)
                    break
        # A DAT_ the corpus uses in a bitwise expression is a
        # byte-sized flag as well.
        for d in sorted(os.listdir(corpus_dir)):
            if not d.endswith(".c"):
                continue
            text = open(os.path.join(corpus_dir, d), errors="replace").read()
            for m in re.finditer(r"(DAT_[0-9a-f]+)\s*[|&^]\s*(DAT_[0-9a-f]+)",
                                 text):
                for g in m.groups():
                    if g in dats:
                        byte_sized.add(g)

    # ---- the vtables -------------------------------------------------
    # The original table's slots hold the original image's addresses.
    # Each one that names a function the corpus defines becomes that
    # function's address in the port; the rest become the shared
    # unresolved stub, so a call that reaches one is visible rather than
    # fatal.
    #
    # A table ends where the next one begins: a zero word, or the next
    # table's negative offset-to-top.
    lines = ["/* Generated by tools/mkglobals.py - do not edit. */",
             '#include <stdlib.h>',
             '#include "legacy.h"',
             '#include "port_globals.h"',
             "",
             "/* A vtable slot whose function the corpus does not have.",
             "   Calling it is a gap in the port, not a crash. */",
             "void *port_unresolved_vfunc(void) {",
             "    return 0;",
             "}",
             ""]
    for sig, body in MANUAL_VTABLE_FUNCS.values():
        lines.append("%s { %s }" % (sig, body))
    lines += [
             "",
             "/* The vtables.  Each entry is the port's own function; the",
             "   original table held the original image's addresses. */",
             ""]
    # A PTR_LAB_ table whose slots all point at printable strings in the
    # code section is a string table, not a vtable.  The strings live in
    # g_text_data, so point at the copied bytes instead of the original
    # image's addresses.
    text_string_tables = {}
    for name in list(ptrs):
        if not name.startswith("PTR_LAB_"):
            continue
        addr = ptrs[name]
        vals = []
        for i in range(256):
            w = struct.unpack("<I", code[addr - cb + i * 4:
                                       addr - cb + i * 4 + 4])[0]
            if not (cb <= w < cb + cs):
                break
            vals.append(w)
        if vals and all(32 <= b < 127 or b == 0
                        for b in code[vals[0] - cb:vals[0] - cb + 4]):
            text_string_tables[name] = (addr, vals)
            del ptrs[name]

    # A DAT_ referenced as (&DAT_x)[i] is the start of a table of
    # pointers to code-section strings.  Those tables overlap (one DAT_
    # can point into the middle of another), so keep one array per
    # referenced start.
    text_string_arrays = {}
    dat_array_starts = set()
    for d in sorted(os.listdir(corpus_dir)):
        if not d.endswith(".c"):
            continue
        text = open(os.path.join(corpus_dir, d), errors="replace").read()
        dat_array_starts.update(
            re.findall(r"\(&(DAT_[0-9a-f]+)\)\[", text))
    for name in sorted(dat_array_starts):
        addr = int(name[4:], 16)
        if not (cb <= addr < cb + cs):
            continue
        vals = []
        for i in range(256):
            w = struct.unpack("<I", code[addr - cb + i * 4:
                                       addr - cb + i * 4 + 4])[0]
            if not (cb <= w < cb + cs):
                break
            b = code[w - cb:w - cb + 256].split(b"\0")[0]
            if not b or any(c < 32 or c >= 127 for c in b):
                break
            vals.append(w)
        if len(vals) >= 2:
            text_string_arrays[name] = vals
            dats.pop(name, None)

    unresolved = []
    slot_counts = {}
    for name in sorted(ptrs):
        addr = ptrs[name]
        slots = []
        for i in range(256):
            w = struct.unpack("<I", code[addr - cb + i * 4:
                                         addr - cb + i * 4 + 4])[0]
            if w == 0 or not (cb <= w < cb + cs):
                break
            target = w & ~1
            sym = VTABLE_SLOT_OVERRIDES.get((name, i)) or corpus.get(target)
            if sym is None:
                unresolved.append((name, i, w))
                slots.append("(void *)port_unresolved_vfunc")
            else:
                slots.append("(void *)%s" % sym)
        slot_counts[name] = max(len(slots), 1)
        lines.append("void *const %s[%d] = {%s};" %
                     (name, slot_counts[name],
                      ", ".join(slots) if slots else "0"))
        lines.append("")

    for name, slots in MANUAL_VTABLES.items():
        lines.append("void *const %s[%d] = {%s};" %
                     (name, len(slots),
                      ", ".join("(void *)%s" % slot for slot in slots)))
        lines.append("")

    for name in sorted(text_string_tables):
        _, vals = text_string_tables[name]
        lines.append("void *const %s[%d] = {%s};" %
                     (name, len(vals),
                      ", ".join("(void *)(g_text_data + %d)" % (v - cb)
                                for v in vals)))
        lines.append("")

    for name in sorted(text_string_arrays):
        vals = text_string_arrays[name]
        lines.append("const char *const %s[%d] = {%s};" %
                     (name, len(vals),
                      ", ".join("(const char *)(g_text_data + %d)" % (v - cb)
                                for v in vals)))
        lines.append("")

    # ---- the words ---------------------------------------------------
    # A DAT_ the corpus uses as a pointer is one: the game's own
    # variables hold pointers, and the corpus does pointer arithmetic
    # on them.  A word would turn "ptr + 0x1a4" into integer
    # arithmetic, and the code would read the wrong place.
    # A word that the corpus only ever adds to is a word, not a
    # pointer; the compiler says so when it disagrees.
    # These data words are relocated addresses of strings in the text
    # section, not integers.  Treating them as raw offsets makes strlen
    # and the path helpers fault.
    TEXT_POINTER_GLOBALS = {
        "DAT_00400014", "DAT_0040001c", "DAT_00400020",
        "DAT_00400024", "DAT_00400028",
    }
    NOT_POINTERS = {
        "DAT_00400000", "DAT_00400058", "DAT_004000f8", "DAT_00400160",
    }
    # A pointer the corpus adds *byte* offsets to.  Ghidra prints the
    # offset from the original ARM instruction, so the C type must not
    # scale it.  DAT_00400234 is the string pool: its fields are at
    # +0x1a4 and +0x190, not +0x690 and +0x640.
    BYTE_POINTERS = {"DAT_00400234", "DAT_00400134", "DAT_004000e8"}
    pointer_words = set()
    for name in list(dats):
        if name in byte_sized:
            continue
        pat = re.escape(name)
        for f in sorted(os.listdir(corpus_dir)):
            if not f.endswith(".c"):
                continue
            text = open(os.path.join(corpus_dir, f), errors="replace").read()
            if re.search(r"%s\s*\+\s*0x[0-9a-f]+" % pat, text) or \
               re.search(r"\(\s*int\s*\*\s*\)\s*%s" % pat, text):
                if name not in NOT_POINTERS:
                    pointer_words.add(name)
                break

    # The text section's data is copied into one array.  The words the
    # corpus takes the address of live inside it.
    #
    # A table of function pointers lives in the code section too, and
    # the corpus treats it as a vtable.  The original table holds the
    # original image's addresses, so the port has to write the port's
    # own addresses there instead.  A table is a run of words that all
    # name a function the corpus has; a string is not.
    # The tables of function pointers the code section holds are
    # patched at startup, because a byte array cannot hold the port's
    # own addresses.  A table is a run of words that all name a
    # function the corpus has; a string is not.
    patches = []
    word = 0
    while word < cs // 4:
        run = []
        while word + len(run) < cs // 4:
            v = struct.unpack_from("<I", code, (word + len(run)) * 4)[0]
            target = v & ~1
            if not (cb <= target < cb + cs) or target not in corpus:
                break
            run.append(target)
        if run:
            # A table ends where a zero word follows it.
            after = word + len(run)
            terminated = (after * 4 < cs and
                          struct.unpack_from("<I", code, after * 4)[0] == 0)
            if len(run) >= 3 or (len(run) >= 2 and terminated):
                for i, target in enumerate(run):
                    patches.append((word + i, corpus[target]))
        word += max(len(run), 1)

    lines.append("/* The code section's data.  The corpus takes the address")
    lines.append("   of the blobs inside it; the tables of function")
    lines.append("   pointers it finds there are patched at startup. */")
    lines.append("unsigned char g_text_data[%d] = {" % cs)
    for i in range(0, cs, 16):
        chunk = code[i:i + 16]
        lines.append("    " + ", ".join("0x%02x" % b for b in chunk) + ",")
    lines.append("};")
    lines.append("")
    lines.append("/* The tables in the code section, and the port's own")
    lines.append("   functions that take their place. */")
    for decl in MANUAL_TEXT_DECLS:
        lines.append(decl)
    lines.append("struct TextPatch { unsigned int offset; void *target; };")
    lines.append("static const struct TextPatch kTextPatches[] = {")
    for off, sym in patches:
        lines.append("    {0x%08x, (void *)%s}," % (off * 4, sym))
    for addr, sym in sorted(MANUAL_TEXT_PATCHES.items()):
        lines.append("    {0x%08x, (void *)%s}," % (addr - cb, sym))
    lines.append("};")
    lines.append("")
    lines.append("void port_patch_text_data(void)")
    lines.append("{")
    lines.append("    size_t i;")
    lines.append("    for (i = 0; i < sizeof(kTextPatches) / sizeof(kTextPatches[0]); i++) {")
    lines.append("        *(void **)(g_text_data + kTextPatches[i].offset) =")
    lines.append("            kTextPatches[i].target;")
    lines.append("    }")
    lines.append("}")
    lines.append("")

    lines.append("/* The game's own variables. */")
    bss_end = db + ds + h.get("bss_size", 0)
    for name in sorted(dats, key=lambda n: dats[n]):
        addr = dats[name]
        if db + ds <= addr < bss_end:
            # Uninitialised, but the corpus uses it: a zeroed word.
            if name in byte_sized:
                lines.append("uint8_t %s = 0;" % name)
            elif name in BYTE_POINTERS:
                lines.append("char *%s = 0;" % name)
            elif name in pointer_words:
                lines.append("int *%s = 0;" % name)
            else:
                lines.append("uint32_t %s = 0;" % name)
            continue
        if db <= addr < db + ds:
            v = struct.unpack("<I", data[addr - db:addr - db + 4])[0]
            if name in TEXT_POINTER_GLOBALS and cb <= v < cb + cs:
                lines.append("const char *const %s = (const char *)(g_text_data + %d);"
                             % (name, v - cb))
            elif name in byte_sized:
                lines.append("uint8_t %s = 0x%02x;" % (name, v & 0xff))
            elif name in BYTE_POINTERS:
                lines.append("char *%s = (char *)0x%08x;" % (name, v))
            elif name in pointer_words:
                lines.append("int *%s = (int *)0x%08x;" % (name, v))
            else:
                lines.append("uint32_t %s = 0x%08x;" % (name, v))

    # A DAT_ inside the text section names a blob the code section
    # holds - a string, most of the time.  The corpus only ever takes
    # its address, so it has to point at the original bytes.  The blob
    # is copied whole, so the string keeps its length and its
    # terminator.
    lines.append("")
    lines.append("/* The blobs the text section holds, as pointers into it. */")
    for name in sorted(dats, key=lambda n: dats[n]):
        addr = dats[name]
        if cb <= addr < cb + cs:
            lines.append("const char *const %s = (const char *)(g_text_data + %d);"
                         % (name, addr - cb))

    with open(out_c, "w") as fh:
        fh.write("\n".join(lines) + "\n")

    # ---- the header --------------------------------------------------
    with open(out_h, "w") as fh:
        fh.write("/* Generated by tools/mkglobals.py - do not edit. */\n")
        fh.write("#ifndef PORT_GLOBALS_H\n#define PORT_GLOBALS_H\n")
        fh.write("#include <stdint.h>\n\n")
        fh.write("extern unsigned char g_text_data[];\n")
        fh.write("extern void port_patch_text_data(void);\n")
        fh.write("extern void *port_unresolved_vfunc(void);\n\n")
        bss_end = db + ds + h.get("bss_size", 0)
        for name in sorted(dats, key=lambda n: dats[n]):
            addr = dats[name]
            if db + ds <= addr < bss_end:
                if name in byte_sized:
                    fh.write("extern uint8_t %s;\n" % name)
                elif name in BYTE_POINTERS:
                    fh.write("extern char *%s;\n" % name)
                elif name in pointer_words:
                    fh.write("extern int *%s;\n" % name)
                else:
                    fh.write("extern uint32_t %s;\n" % name)
            elif db <= addr < db + ds:
                v = struct.unpack("<I", data[addr - db:addr - db + 4])[0]
                if name in TEXT_POINTER_GLOBALS and cb <= v < cb + cs:
                    fh.write("extern const char *const %s;\n" % name)
                elif name in byte_sized:
                    fh.write("extern uint8_t %s;\n" % name)
                elif name in BYTE_POINTERS:
                    fh.write("extern char *%s;\n" % name)
                elif name in pointer_words:
                    fh.write("extern int *%s;\n" % name)
                else:
                    fh.write("extern uint32_t %s;\n" % name)
        fh.write("\n")
        for name in sorted(dats, key=lambda n: dats[n]):
            addr = dats[name]
            if cb <= addr < cb + cs:
                fh.write("extern const char *const %s;\n" % name)
        fh.write("\n")
        for name in sorted(ptrs):
            fh.write("extern void *const %s[%d];\n" % (name, slot_counts[name]))
        for name, slots in MANUAL_VTABLES.items():
            fh.write("extern void *const %s[%d];\n" % (name, len(slots)))
        for name in sorted(text_string_tables):
            fh.write("extern void *const %s[%d];\n" %
                     (name, len(text_string_tables[name][1])))
        for name in sorted(text_string_arrays):
            fh.write("extern const char *const %s[%d];\n" %
                     (name, len(text_string_arrays[name])))
        fh.write("\nvoid *port_loading_screen_init(void *, void *);\n")
        fh.write("void *port_attraction_scene_set_app(void *, void *);\n")
        fh.write("void *port_loading_screen_noop(void *);\n")
        fh.write("\n#endif\n")

    print("globals: %d vtables, %d words (%d in the data section)" %
          (len(ptrs), len(dats), sum(1 for a in dats.values()
                                     if db <= a < db + ds)))
    if unresolved:
        print("unresolved vtable slots: %d" % len(unresolved))
        for n, i, w in unresolved[:12]:
            print("   %s[%d] = 0x%08x" % (n, i, w))
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
