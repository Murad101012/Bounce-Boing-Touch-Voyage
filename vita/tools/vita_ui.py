"""Validate Vita UI labels and turn the checked-in font subset into C data."""
from pathlib import Path
import json
import re
import sys
import struct
import zlib

UI = Path("vita/ui")
LANGS = "en ru fr it de es zh-Hans zh-Hant".split()
TILE = 18
RECORD = struct.Struct("<HB324s")


def labels():
    head, *lines = (UI / "labels.txt").read_text(encoding="utf-8").splitlines()
    if head.split("|") != ["key", *LANGS]:
        raise ValueError("UI language order changed")
    data = {}
    for line in lines:
        name, *words = line.split("|")
        if name in data or not re.fullmatch("[a-z_]+", name):
            raise ValueError("Bad UI label " + name)
        if len(words) != len(LANGS) or not all(words) or max(len(w.encode()) for w in words) > 120:
            raise ValueError("Incomplete or long UI label " + name)
        data[name] = words
    return data


def alphabet(data):
    return sorted(set("".join("".join(words) for key, words in data.items()
                              if key not in ("stick", "aim"))) | set(map(chr, range(32, 127))) - {"|"})


def bake(data, path):
    # Only font maintainers need Pillow and the Noto collection.
    from PIL import Image, ImageDraw, ImageFont
    fonts = [ImageFont.truetype(str(path), 15, index=i) for i in (2, 3)]
    tc = set("".join(w[-1] for w in data.values())) - set("".join(w[-2] for w in data.values()))
    out = bytearray()
    for ch in alphabet(data):
        font = fonts[int(ch in tc)]
        im = Image.new("L", (TILE, TILE))
        draw = ImageDraw.Draw(im)
        x0, y0, x1, y1 = draw.textbbox((0, 0), ch, font=font, anchor="ls")
        width = max(round(font.getlength(ch)), x1-x0) + 1
        y = min(18-y1, max(15, -y0))
        if width > TILE or y+y0 < 0:
            raise ValueError("UI glyph too large " + ch)
        draw.text((1-x0,y), ch, font=font, fill=255, anchor="ls")
        out.extend(RECORD.pack(ord(ch), width, im.tobytes()))
    (UI / "menu.glyphs").write_bytes(zlib.compress(out,9))


def emit(data, target):
    glyphs = list(RECORD.iter_unpack(zlib.decompress((UI / "menu.glyphs").read_bytes())))
    chars = [chr(cp) for cp, _, _ in glyphs]
    if chars != sorted(set(chars)) or len(chars) > (512//TILE)*(256//TILE):
        raise ValueError("Invalid menu font or full atlas")
    missing = set(alphabet(data)) - set(chars)
    if missing:
        raise ValueError(f"Rebuild menu.glyphs for {missing}")
    with (target / "port_strings.h").open("w", encoding="utf-8") as f:
        print("enum {", *("UI_"+key+"," for key in data), "UI_COUNT };", file=f)
        print("static const char *const bbv_labels[UI_COUNT][8] = {", file=f)
        for key, words in data.items():
            print(" [UI_" + key + "] = {" + ", ".join(json.dumps(w,ensure_ascii=False) for w in words) + "},", file=f)
        print("};", file=f)
    with (target / "port_font.h").open("w") as f:
        print("#define UI_TILE", TILE, file=f)
        print("static const struct { uint16_t code; uint8_t width, mask[UI_TILE*UI_TILE]; } bbv_font[] = {",file=f)
        for cp, width, pixels in glyphs:
            if not 0 < width <= TILE or (cp != 32 and not any(pixels)):
                raise ValueError("Empty UI glyph " + chr(cp))
            print(" {"+str(cp)+","+str(width)+",{"+",".join(map(str,pixels))+"}},",file=f)
        print("};",file=f)
    print(f"UI: {len(data)} labels in {len(LANGS)} languages, {len(chars)} glyphs")


if __name__ == "__main__":
    data = labels()
    if sys.argv[1] == "--bake":
        bake(data,sys.argv[2])
    else:
        emit(data,Path(sys.argv[1]))
