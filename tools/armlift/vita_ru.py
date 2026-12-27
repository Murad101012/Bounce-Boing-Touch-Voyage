#!/usr/bin/env python3
"""Compile the Russian string block. Retain original language data on the card."""
import os
import re
import shlex
import subprocess
from pathlib import Path
from struct import pack, unpack_from
import sys
from vita_index import sis


def unpack(source):
    pos = 0
    def num(kind="H"):
        nonlocal pos
        x = unpack_from(">" + kind, source, pos)[0]
        pos += 2 if kind == "H" else 4
        return x
    def string():
        nonlocal pos
        length = num()
        pos += length
        return source[pos-length:pos].decode()
    count, flags = num(), num()
    keys = [string() for _ in range(count)]
    before = pos
    n = num()
    ids = [num() for _ in range(n)]
    names = [string() for _ in range(n)]
    offsets = [num("I") for _ in range(n)]
    start = pos
    blocks = []
    for off in offsets:
        pos = start + off
        blocks.append([string() for _ in range(count)])
    return before, start, keys, ids, names, offsets, blocks


def encode(s):
    blob = s.encode()
    return pack(">H", len(blob)) + blob


def make(source):
    before, start, keys, ids, names, offsets, blocks = unpack(source)
    if len(keys) != 143 or ids[0] or names[0] != "English" or 101 in ids:
        raise ValueError("Unexpected language table")
    translations = {}
    for line in Path("vita/ru/strings.txt").read_text().splitlines():
        number, value = line.split(" ", 1)
        idx = int(number)
        if idx in translations:
            raise ValueError(f"Duplicate {idx}")
        translations[idx] = value.replace(r"\n", "\n")
    # Symbols, numeric keys, URLs, whitespace and slash remain language independent.
    literal = set(range(63, 82)) | set(range(127, 131))
    if set(translations) != set(range(143)) - literal:
        raise ValueError("Incomplete translation")
    strings = []
    for i, original in enumerate(blocks[0]):
        text = translations.get(i, original)
        if 32 <= i <= 36:
            # Translate credit headings and leave all contributors' names intact.
            titles = text.split("|")
            if len(titles) != len(re.findall(r"(?m)^-.+?-$", original)):
                raise ValueError(f"Credit headings changed at {i}")
            text = re.sub(r"(?m)^-.+?-$", lambda _: "-" + titles.pop(0) + "-", original)
        tokens = r"\$\{[^}]+\}"
        if re.findall(tokens, text) != re.findall(tokens, original):
            raise ValueError(f"Missing substitution at {keys[i]}")
        strings.append(text)
    # The default slot is 0. Keep slots 1..6 intact and retain English as slot 7.
    ru = b"".join(map(encode, strings))
    order = [*range(1, len(ids)), 0]
    table = pack(">H", len(ids)+1) + b"".join(pack(">H", i) for i in [*ids, 101])
    table += encode(strings[0]) + b"".join(encode(names[i]) for i in order)
    table += pack(">I", 0)
    table += b"".join(pack(">I", len(ru)+(offsets[i]-offsets[1] if i else len(source)-start-offsets[1])) for i in order)
    extra = table + ru
    check = source[:before] + extra + source[start+offsets[1]:] + source[start:start+offsets[1]]
    parsed = unpack(check)
    if parsed[-1] != [strings] + [blocks[i] for i in order]:
        raise ValueError("Localization roundtrip failed")
    return before, start, extra, strings, offsets[1]


def ensure_fonts():
    source = Path("tools/armlift/vita_font.c")
    strips = [Path("vita/ru", name + ".glyphs") for name in ("small", "medium")]
    if all(p.is_file() and p.stat().st_mtime_ns >= source.stat().st_mtime_ns for p in strips):
        return
    Path("tmp").mkdir(exist_ok=True)
    flags = os.environ.get("HOST_CAIRO_FLAGS")
    if not flags:
        flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "cairo"], text=True)
    subprocess.run([os.getenv("HOST_CC", "cc"), "-O2", source, "-o", "tmp/vita_font",
                    *shlex.split(flags)], check=True)
    subprocess.run(["tmp/vita_font"], check=True)


if __name__ == "__main__":
    ensure_fonts()
    info = sis.parse_sis(Path("build/ngage-parts/part3_Game.sis"))
    unit = info["data_units"][info["controller"].get("data_index", 0)]
    files = {f["target"].replace(chr(92), "/").split("/")[-1]: unit[f["file_index"]]
             for f in info["controller"]["files"]}
    source = files["localization.bin"]
    before, start, extra, strings, english = make(source)
    for font in ("SMALL", "MEDIUM"):
        data = files[f"FONT_MENU_{font}.bin"]
        present = {chr(unpack_from(">H", data, i)[0]) for i in range(8, len(data), 12)}
        present.update(chr(i) for i in [0x401, *range(0x410, 0x450), 0x451])
        missing = set(re.sub(r"\$\{[^}]+\}", "", "".join(strings))) - present - {"\n"}
        if missing:
            raise ValueError(f"Missing {font} glyphs: {missing}")
    with Path(sys.argv[1]).open("w") as f:
        print(f"#define RU_POS {before}u\n#define RU_REST {start}u", file=f)
        print(f"#define RU_ENGLISH {english}u", file=f)
        print(f"#define RU_SOURCE_LEN {len(source)}u", file=f)
        print("static const unsigned char ru_strings[] = {", file=f)
        for i in range(0, len(extra), 24):
            print("    " + ",".join(map(str, extra[i:i+24])) + ",", file=f)
        print("};", file=f)
    print(f"Verified {len(strings)} Russian entries, seven previous languages and format tokens")
    with Path(sys.argv[1]).open("a") as f:
        for name, height, colors in (("small",346,27), ("medium",537,78)):
            extension = Path(f"vita/ru/{name}.glyphs").read_bytes()
            rows = int.from_bytes(extension[:2], "little")
            base = "FONT_MENU_" + name.upper()
            if (len(extension) != 794 + rows*256 or max(extension[794:]) >= colors
                    or len(files[base+".ntx"]) != 14 + colors*2 + height*256
                    or len(files[base+".bin"]) != 8 + 12*525):
                raise ValueError("Incompatible font tables")
            for i, expected in enumerate([0x401, *range(0x410, 0x450), 0x451]):
                cp, x, y, w, h, top = unpack_from(">5Hh", extension, 2 + 12*i)
                if cp != expected or x+w > 256 or not height <= y < y+h <= height+rows:
                    raise ValueError(f"Invalid {name} record for U+{expected:04x}")
            print(f"static const unsigned char ru_{name}[] = {{", file=f)
            for i in range(0, len(extension), 24):
                print("    " + ",".join(map(str, extension[i:i+24])) + ",", file=f)
            print("};", file=f)
