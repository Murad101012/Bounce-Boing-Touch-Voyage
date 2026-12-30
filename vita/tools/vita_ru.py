#!/usr/bin/env python3
"""Compile the Russian string block. Retain original language data on the card."""
import ast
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
    return strings


def port_titles():
    # Read the shared translations without executing the desktop packer.
    tree = ast.parse(Path("tools/add_azerbaijani.py").read_text(encoding="utf-8"))
    tables = [n.value for n in ast.walk(tree) if isinstance(n, ast.Assign)
              and any(isinstance(t, ast.Name) and t.id == "PORT_SETTINGS_BY_ID" for t in n.targets)]
    if len(tables) != 1:
        raise ValueError("Review upstream Port Settings labels")
    return ast.literal_eval(tables[0])


def splice(source, ru):
    before, start, keys, ids, names, offsets, blocks = unpack(source)
    titles = port_titles()
    if keys[17] != "MI_MAIN_NGAGE" or ids != [0,1,3,2,4,20,73] or not set(ids) <= titles.keys():
        raise ValueError("Review guest language IDs and menu keys")
    # lang=0 keeps the historical seven-language layout. The default table
    # retains the Vita IDs, including English at 101, to preserve existing saves.
    order = [None,1,2,3,4,5,6,0] if ru else list(range(7))
    new_ids = ids + [101] if ru else ids
    new_names = [ru[0] if i is None else names[i] for i in order]
    directory = pack(">H", len(order)) + b"".join(pack(">H", i) for i in new_ids)
    directory += b"".join(map(encode, new_names))
    parts, expected, size = [], [], 0
    for i in order:
        directory += pack(">I", size)
        if i is None:
            parts.append(b"".join(map(encode, ru)))
            size += len(parts[-1])
            expected.append(ru)
            continue
        block = blocks[i].copy()
        left = start + offsets[i]
        cut = left + sum(len(encode(w)) for w in block[:17])
        tail = cut + len(encode(block[17]))
        end = start + offsets[i+1] if i+1 < len(ids) else len(source)
        block[17] = titles[ids[i]]
        parts += [(left, cut), encode(block[17]), (tail, end)]
        size += end-tail + cut-left + len(parts[-2])
        expected.append(block)
    parts = [(0,before), directory, *parts]
    check = b"".join(source[slice(*part)] if isinstance(part, tuple) else part for part in parts)
    parsed = unpack(check)
    if parsed[2:5] != (keys, new_ids, new_names) or parsed[-1] != expected:
        raise ValueError("Localization roundtrip failed")
    return parts, check


def emit_plan(f, name, parts):
    # Keep the existing game translations on the user's card. Only new
    # strings and length/offset metadata are compiled into the overlay.
    print("static const LocalePart " + name + "[] = {", file=f)
    for part in parts:
        if isinstance(part, tuple):
            print("    {%d, %d, NULL}," % (part[0], part[1]-part[0]), file=f)
        else:
            print("    {0, %d, (const uint8_t[]){" % len(part), file=f)
            for i in range(0, len(part), 24):
                print("        " + ",".join(map(str, part[i:i+24])) + ",", file=f)
            print("    }},", file=f)
    print("};", file=f)


def ensure_fonts():
    source = Path("vita/tools/vita_font.c")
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
    strings = make(source)
    for font in ("SMALL", "MEDIUM"):
        data = files[f"FONT_MENU_{font}.bin"]
        present = {chr(unpack_from(">H", data, i)[0]) for i in range(8, len(data), 12)}
        present.update(chr(i) for i in [0x401, *range(0x410, 0x450), 0x451])
        missing = set(re.sub(r"\$\{[^}]+\}", "", "".join(strings))) - present - {"\n"}
        missing.update(set("".join(port_titles().values())) - present)
        if missing:
            raise ValueError(f"Missing {font} glyphs: {missing}")
    with Path(sys.argv[1]).open("w") as f:
        print(f"#define RU_SOURCE_LEN {len(source)}u", file=f)
        emit_plan(f, "ru_parts", splice(source, strings)[0])
        emit_plan(f, "stock_parts", splice(source, None)[0])
    print(f"Verified {len(strings)} Russian entries, seven upstream menu labels and format tokens")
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
