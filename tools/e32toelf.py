#!/usr/bin/env python3
"""
Convert a Symbian E32Image into an ELF32 little-endian ARM executable so
that Ghidra (and other ELF tooling) can analyse it.

Design notes
------------
* The E32 is ROM-linked: code sits at `code_base`, data at `data_base`, and
  all absolute addresses inside the image are already final. File offsets are
  therefore free to be re-laid-out; only the virtual addresses must be kept.
* The E32 import table records, per DLL, the offsets of the import address
  table (IAT) slots. Each slot is 8 bytes: [ordinal:u32][resolved addr:u32].
  Naming the slot addresses lets a decompiler show the import at the use site.
* Import ordinals are turned into symbol names via an optional ordinal map
  (JSON: {"dll": {"ordinal": "name"}}), falling back to `dll_ord<N>`.
"""
import json
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e32parse as E

# ---- ELF constants -------------------------------------------------------
ET_EXEC = 2
EM_ARM = 40
PT_LOAD = 1
PF_X, PF_W, PF_R = 1, 2, 4
SHT_NULL = 0
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_NOBITS = 8
STT_NOTYPE, STT_OBJECT, STT_FUNC = 0, 1, 2
STB_LOCAL, STB_GLOBAL, STB_WEAK = 0, 1, 2
SHF_WRITE, SHF_ALLOC, SHF_EXECINSTR = 0x1, 0x2, 0x4

EHDR_SIZE = 52
PHDR_SIZE = 32
SHDR_SIZE = 40
SYM_SIZE = 16


def clean_dll_name(raw):
    """Strip the Symbian TFileName UID decoration: libz{..}[..].dll -> libz.dll"""
    name = raw.split("{")[0].split("[")[0]
    if name.lower().endswith(".dll"):
        return name
    return name + ".dll"


def build_symbols(h, ordinal_map, thunk_base, extra_symbols=None):
    """Return (symbols, import_stubs).

    Each E32 import IAT entry is 8 bytes: [ordinal:u32][resolved addr:u32].
    The second word is what the Symbian loader patches with the real
    function address, and what the call sites dereference. We replace it
    with the address of a synthetic stub so that a decompiler resolves the
    call to a distinct, named symbol instead of an anonymous ordinal.
    """
    syms = []
    stubs = []          # (address, arm_bytes)
    orig_iat = []       # (dll, ordinal, original second word)

    def add(name, value, size, bind, typ, shndx):
        syms.append((name, value, size, (bind << 4) | typ, shndx))

    # Exports: the E32 export table holds absolute code addresses with the
    # low bit set for functions built as Thumb code.
    exports = E.parse_exports(h)
    thumb_addrs = []
    for i, addr in enumerate(exports):
        name = None
        if h.get("export_names") and i < len(h["export_names"]):
            name = h["export_names"][i]
        if not name:
            name = f"export_ord_{i + 1}"
        is_thumb = bool(addr & 1)
        addr &= ~1
        typ = STT_FUNC if (h["code_base"] <= addr < h["code_base"] + h["code_size"]) else STT_OBJECT
        add(name, addr, 0, STB_GLOBAL, typ, 1)
        if is_thumb and typ == STT_FUNC:
            thumb_addrs.append((i, addr))

    # ARM mapping symbols: Ghidra (and the ARM ABI) use $t/$a to switch
    # between Thumb and ARM code.  A Thumb export owns the bytes up to the
    # next export that is not Thumb.
    if thumb_addrs:
        thumb_set = {a for _i, a in thumb_addrs}
        for i, addr in thumb_addrs:
            add("$t", addr, 0, STB_LOCAL, STT_NOTYPE, 1)
            nxt = exports[i + 1] & ~1 if i + 1 < len(exports) else None
            if nxt is not None and nxt not in thumb_set:
                add("$a", nxt, 0, STB_LOCAL, STT_NOTYPE, 1)

    # Extra symbols: the data words the decompiler named after their
    # address.  They are already in the image, so they only need a name
    # and the section they live in.
    for name, value in (extra_symbols or []):
        if h["code_base"] <= value < h["code_base"] + h["code_size"]:
            add(name, value, 4, STB_GLOBAL, STT_NOTYPE, 1)
        elif h["data_base"] <= value < h["data_base"] + h["data_size"]:
            add(name, value, 4, STB_GLOBAL, STT_NOTYPE, 2)

    # Imports: one synthetic stub per IAT slot.
    imports, _ = E.parse_imports(h)
    stub_index = 0
    skipped = []
    for dll_raw, slots in imports:
        dll = clean_dll_name(dll_raw)
        base_name = dll[:-4] if dll.lower().endswith(".dll") else dll
        table = ordinal_map.get(dll, {}) if ordinal_map else {}
        for slot in slots:
            ordinal = E.read_ordinals(h, slot)
            # A genuine IAT slot starts with a plausible import ordinal.
            # Some import-table entries instead point into the RTTI /
            # typeinfo array; patching those would corrupt the RTTI, so
            # they are left untouched and reported as unresolved.
            if ordinal is None or not (1 <= ordinal <= 0xFFFF):
                skipped.append((dll, slot, ordinal))
                continue
            sym = table.get(str(ordinal)) or table.get(ordinal)
            if not sym:
                sym = f"{base_name}_ord{ordinal}"
            thunk = thunk_base + stub_index * 4
            stubs.append((thunk, b"\x1e\xff\x2f\xe1"))  # bx lr
            add(sym, thunk, 4, STB_GLOBAL, STT_FUNC, 4)
            orig_iat.append((dll, ordinal, slot, thunk))
            stub_index += 1
    return syms, stubs, orig_iat, skipped


def make_elf(h, syms, stubs, orig_iat, out_path, thunk_base):
    code = bytearray(h["payload"][h["code_offset"]:
                                h["code_offset"] + h["code_size"]])
    data = b""
    if h["data_size"] and h["data_offset"]:
        data = h["payload"][h["data_offset"]:h["data_offset"] + h["data_size"]]
    bss = h["bss_size"]

    # Patch the IAT: replace the loader-patched address word with the
    # address of the synthetic stub for that import.
    for dll, ordinal, slot, thunk in orig_iat:
        p = h["code_offset"] + slot + 4
        if p + 4 > len(code):
            # The import address table can live past the code section
            # (small ROM-less DLLs put it in the trailing data area).
            code.extend(b"\x00" * (p + 4 - len(code)))
        struct.pack_into("<I", code, p, thunk)

    # ---- lay out the file ----
    off = EHDR_SIZE
    phnum = 3
    off += PHDR_SIZE * phnum
    off = (off + 15) & ~15

    text_off = off
    off += len(code)
    data_off = off if data else 0
    off += len(data)
    thunk_off = off
    off += len(stubs) * 4
    off = (off + 3) & ~3

    # symbol table
    symtab_off = off
    # Build string table first (we need its size to place shstrtab).
    strtab = b"\x00"
    sym_offsets = {}

    def add_str(s):
        nonlocal strtab
        if s in sym_offsets:
            return sym_offsets[s]
        sym_offsets[s] = len(strtab)
        strtab += s.encode() + b"\x00"
        return sym_offsets[s]

    # reserved symbol 0
    entries = [(0, 0, 0, 0, 0)]
    # a STT_FILE symbol
    entries.append((add_str(os.path.basename(out_path)), 0, 0,
                    (STB_LOCAL << 4) | STT_NOTYPE, 0xFFF1))

    shstr = b"\x00"
    shstr_offsets = {}

    def add_shstr(s):
        nonlocal shstr
        if s in shstr_offsets:
            return shstr_offsets[s]
        shstr_offsets[s] = len(shstr)
        shstr += s.encode() + b"\x00"
        return shstr_offsets[s]

    # section symbols (1=.text 2=.data 3=.bss 4=.imports)
    entries.append((0, 0, 0, (STB_LOCAL << 4) | STT_NOTYPE, 1))
    entries.append((0, 0, 0, (STB_LOCAL << 4) | STT_NOTYPE, 2))
    entries.append((0, 0, 0, (STB_LOCAL << 4) | STT_NOTYPE, 3))
    entries.append((0, 0, 0, (STB_LOCAL << 4) | STT_NOTYPE, 4))

    for name, value, size, info, shndx in syms:
        entries.append((add_str(name), value, size, info, shndx))

    symtab_size = len(entries) * SYM_SIZE
    strtab_off = symtab_off + symtab_size
    off = strtab_off + len(strtab)

    shstrtab_off = off
    off += 0  # size is only known after the section names are collected

    # ---- section headers (collecting .shstrtab names) ----
    sections = []
    # 0: NULL
    sections.append((0, 0, 0, 0, 0, 0, 0, 0, 0, 0))
    # 1: .text
    sections.append((add_shstr(".text"), SHT_PROGBITS,
                     SHF_ALLOC | SHF_EXECINSTR, h["code_base"], text_off,
                     len(code), 0, 0, 4, 16))
    # 2: .data
    sections.append((add_shstr(".data"), SHT_PROGBITS,
                     SHF_ALLOC | SHF_WRITE, h["data_base"], data_off,
                     len(data), 0, 0, 4, 8))
    # 3: .bss
    sections.append((add_shstr(".bss"), SHT_NOBITS,
                     SHF_ALLOC | SHF_WRITE, h["data_base"] + len(data), 0,
                     bss, 0, 0, 4, 8))
    # 4: .imports (synthetic thunks for E32 imports)
    sections.append((add_shstr(".imports"), SHT_PROGBITS,
                     SHF_ALLOC | SHF_EXECINSTR, thunk_base, thunk_off,
                     len(stubs) * 4, 0, 0, 4, 4))
    # 5: .symtab  (link -> index of .strtab)
    sections.append((add_shstr(".symtab"), SHT_SYMTAB, 0, 0, symtab_off,
                     symtab_size, 6, len(entries), 4, 16))
    # 6: .strtab
    sections.append((add_shstr(".strtab"), SHT_STRTAB, 0, 0, strtab_off,
                     len(strtab), 0, 0, 1, 0))
    # 7: .shstrtab -- reserve its own name first, then size it
    shstrtab_name = add_shstr(".shstrtab")
    shstrtab_size = len(shstr)
    sections.append((shstrtab_name, SHT_STRTAB, 0, 0, shstrtab_off,
                     shstrtab_size, 0, 0, 1, 0))

    off = shstrtab_off + shstrtab_size
    off = (off + 3) & ~3
    shoff = off

    # ---- program headers ----
    phdrs = []
    phdrs.append((PT_LOAD, 0, h["code_base"], text_off, len(code), len(code),
                  PF_R | PF_X, 0x1000))
    phdrs.append((PT_LOAD, 0, h["data_base"], data_off, len(data),
                  len(data) + bss, PF_R | PF_W, 0x1000))
    phdrs.append((PT_LOAD, 0, h["data_base"] + len(data), 0, 0, bss,
                  PF_R | PF_W, 0x1000))

    # ---- assemble ----
    buf = bytearray(shoff + SHDR_SIZE * len(sections))
    # ELF header
    ident = b"\x7fELF" + bytes([1, 1, 1, 0]) + b"\x00" * 8
    ehdr = ident + struct.pack(
        "<HHIIIIIHHHHHH",
        ET_EXEC, EM_ARM, 1, h["code_base"] + h["entry_point"],
        EHDR_SIZE, shoff, 0,
        EHDR_SIZE, PHDR_SIZE, phnum,
        SHDR_SIZE, len(sections), len(sections) - 1)
    buf[0:len(ehdr)] = ehdr

    p = EHDR_SIZE
    for (p_type, p_off, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags,
         p_align) in phdrs:
        struct.pack_into("<IIIIIIII", buf, p, p_type, p_off, p_vaddr, p_paddr,
                         p_filesz, p_memsz, p_flags, p_align)
        p += PHDR_SIZE

    buf[text_off:text_off + len(code)] = code
    if data:
        buf[data_off:data_off + len(data)] = data
    for i, (_addr, stubbytes) in enumerate(stubs):
        p = thunk_off + i * 4
        buf[p:p + 4] = stubbytes

    p = symtab_off
    for (nameoff, value, size, info, shndx) in entries:
        struct.pack_into("<IIIBBH", buf, p, nameoff, value, size, info, 0,
                         shndx)
        p += SYM_SIZE
    buf[strtab_off:strtab_off + len(strtab)] = strtab

    p = shstrtab_off
    buf[p:p + len(shstr)] = shstr

    p = shoff
    for (name, typ, flags, addr, offset, size, link, info, align,
         entsize) in sections:
        struct.pack_into("<IIIIIIIIII", buf, p, name, typ, flags, addr,
                         offset, size, link, info, align, entsize)
        p += SHDR_SIZE

    with open(out_path, "wb") as fh:
        fh.write(buf)
    return {
        "text": (h["code_base"], len(code)),
        "data": (h["data_base"], len(data)),
        "bss": bss,
        "symbols": len(entries) - 4,
        "entry": h["code_base"] + h["entry_point"],
    }


def main():
    src = sys.argv[1]
    dst = sys.argv[2]
    ordmap_path = sys.argv[3] if len(sys.argv) > 3 else None
    symmap_path = sys.argv[4] if len(sys.argv) > 4 else None
    ordinal_map = {}
    if ordmap_path and os.path.exists(ordmap_path):
        with open(ordmap_path) as fh:
            ordinal_map = json.load(fh)
    extra_symbols = []
    if symmap_path and os.path.exists(symmap_path):
        with open(symmap_path) as fh:
            for line in fh:
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                name, _, value = line.rpartition("\t")
                if not name or not value:
                    continue
                extra_symbols.append((name, int(value, 16)))

    h = E.parse(src)
    thunk_base = 0x10000000
    syms, stubs, orig_iat, skipped = build_symbols(h, ordinal_map, thunk_base,
                                                 extra_symbols)
    info = make_elf(h, syms, stubs, orig_iat, dst, thunk_base)
    print(f"{src} -> {dst}")
    print(f"  text  0x{info['text'][0]:08X} + {info['text'][1]} bytes")
    print(f"  data  0x{info['data'][0]:08X} + {info['data'][1]} bytes")
    print(f"  bss   {info['bss']} bytes")
    print(f"  entry 0x{info['entry']:08X}")
    print(f"  import stubs {len(stubs)} at 0x{thunk_base:08X}")
    print(f"  symbols {info['symbols']}")
    if skipped:
        bydll = {}
        for d, sl, o in skipped:
            bydll[d] = bydll.get(d, 0) + 1
        print(f"  unresolved import slots: {len(skipped)}  " +
              ", ".join(f"{d.split('{')[0]}={n}" for d, n in sorted(bydll.items())))


if __name__ == "__main__":
    main()
