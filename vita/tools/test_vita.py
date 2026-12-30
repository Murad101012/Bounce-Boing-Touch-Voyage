#!/usr/bin/env python3
"""Host regression test for the Vita cache reader. Run at the repository root."""
import ctypes as c
from pathlib import Path
import subprocess
import tempfile
import sys

import vita_ru

from vita_index import generate, sis, repair_hgr_map


def check(work):
    subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-Ivita",
                    "vita/tools/test_vita_memory.c", "-o", work / "test_memory"], check=True)
    subprocess.run([work / "test_memory"], check=True)
    image = Path("game.n-gage")
    package = Path("build/ngage-parts/part3_Game.sis")
    repaired = repair_hgr_map(package)
    header = generate(image, package, Path("build"), repaired)
    (work / "ngage_index.h").write_text(header)
    lib = work / "ngage.so"
    subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-O2", "-fPIC", "-shared",
                    "-I", str(work), "vita/ngage.c", "-lz", "-o", str(lib)], check=True)
    reader = c.CDLL(str(lib))
    reader.ng_open.restype = c.c_char_p
    reader.ng_open.argtypes = [c.c_char_p, c.c_char_p, c.c_void_p]
    reader.ng_close.restype = None
    reader.ng_raw_size.argtypes = [c.c_char_p, c.POINTER(c.c_uint32)]
    reader.ng_read.restype = c.c_void_p
    reader.ng_read.argtypes = [c.c_char_p, c.POINTER(c.c_size_t)]
    free = c.CDLL(None).free
    free.argtypes = [c.c_void_p]
    free.restype = None
    cache = work / "game.cache"
    partial = work / "game.cache.tmp"
    wrong = work / "other.n-gage"

    def start(source):
        return reader.ng_open(bytes(source), bytes(cache), None)

    def verify(name, reference):
        length = c.c_size_t()
        ptr = reader.ng_read(name.encode(), c.byref(length))
        try:
            assert ptr and c.string_at(ptr, length.value) == reference, name
        finally:
            free(ptr)

    assert start(wrong) and not cache.exists()
    partial.write_bytes(b"interrupted")
    assert start(image) is None and not partial.exists()
    info = sis.parse_sis(package)
    ctrl = info["controller"]
    files = info["data_units"][ctrl.get("data_index", 0)]
    expected = {}
    for item in ctrl["files"]:
        name = item["target"].replace(chr(92), "/").split("/")[-1]
        if name.lower().endswith((".exe", ".exev", ".dll")) and name not in (
                "Bounce3D.exe", "NRenderer16_2000afc0.dll"):
            continue
        expected[name] = files[item["file_index"]]
    # The Vita loader applies the shared HGR repairs before caching.
    for name, fixed in repaired.items():
        assert name in expected and len(expected[name]) == len(fixed), name
        expected[name] = fixed
    for name, data in expected.items():
        verify(name, data)
        n = c.c_uint32()
        assert reader.ng_raw_size(name.encode(), c.byref(n)) and n.value == len(data), name
    for file in ("nrenderer-rebased.dll", "recomp/game/text.bin", "recomp/game/data.bin"):
        path = Path("build") / file
        verify(path.name, path.read_bytes())
    assert not reader.ng_read(b"../missing", c.byref(c.c_size_t()))
    reader.ng_close()
    print(f"Compared {len(expected)} files, two executable sections and the renderer")
    original = cache.read_bytes()
    stamp = cache.stat().st_mtime_ns
    assert start(wrong) is None and cache.stat().st_mtime_ns == stamp
    verify("Bounce3D.exe", expected["Bounce3D.exe"])
    reader.ng_close()
    damaged = bytearray(original)
    damaged[-1] ^= 1
    cache.write_bytes(damaged)
    wrong.write_bytes(b"short")
    assert start(wrong) and cache.read_bytes() == damaged
    bad = bytearray(image.read_bytes())
    bad[len(bad) // 2] ^= 1
    wrong.write_bytes(bad)
    assert start(wrong) and cache.read_bytes() == damaged and not partial.exists()
    assert start(image) is None and cache.read_bytes() == original
    reader.ng_close()
    cache.write_bytes(original[:32])
    assert start(image) is None and cache.read_bytes() == original
    reader.ng_close()
    print("Passed missing, truncated and corrupt input, warm boot, interrupted extraction and cache recovery")

    # Reopen exactly the old cache with the RU runtime and check actual loaded bytes.
    subprocess.run([sys.executable, "vita/tools/vita_ru.py", work / "ru_strings.h"], check=True)
    lib = work / "ru.so"
    (work / "language.c").write_text("int nga_lang_ru = 1;\n")
    subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-O2", "-fPIC", "-shared",
                    "-DNGA_RU", "-I", str(work), "vita/ngage.c", "vita/ru.c", work / "language.c", "-lz", "-o", str(lib)], check=True)
    ru_reader = c.CDLL(str(lib))
    for symbol in ("ng_open", "ng_read", "ng_close", "ng_raw_size"):
        a, b = getattr(ru_reader, symbol), getattr(reader, symbol)
        a.argtypes, a.restype = b.argtypes, b.restype
    reader = ru_reader
    assert start(wrong) is None
    assert not reader.ng_has_bad_skybean02()
    loc = expected["localization.bin"]
    menu = vita_ru.port_titles()
    _, _, keys, ids, names, _, original_blocks = vita_ru.unpack(loc)
    assert keys[17] == "MI_MAIN_NGAGE"
    assert menu[0] == "Port Settings" and len(ids) == 7
    # Verify the bytes returned by C independently of the splice plan,
    # including the English-first legacy layout on the exact same cache.
    def check_titles(extended):
        c.c_int.in_dll(ru_reader, "nga_lang_ru").value = int(extended)
        length = c.c_size_t()
        ptr = reader.ng_read(b"localization.bin", c.byref(length))
        assert ptr and not reader.ng_raw_size(b"localization.bin", c.byref(n))
        try:
            raw = c.string_at(ptr, length.value)
        finally:
            free(ptr)
        _, _, got_keys, got_ids, got_names, _, blocks = vita_ru.unpack(raw)
        assert got_keys == keys and got_ids == (ids+[101] if extended else ids)
        assert got_names == (["Русский"]+names[1:]+names[:1] if extended else names)
        if extended:
            assert blocks[0] == vita_ru.make(loc) and blocks[0][17] == "Настройки порта"
        for i, source in enumerate(original_blocks):
            expected_block = source.copy()
            expected_block[17] = menu[ids[i]]
            assert blocks[7 if extended and i == 0 else i] == expected_block
        return raw

    check_titles(False)
    verify("FONT_MENU_SMALL.bin", expected["FONT_MENU_SMALL.bin"])
    verify("FONT_MENU_MEDIUM.ntx", expected["FONT_MENU_MEDIUM.ntx"])
    localized = {"localization.bin": check_titles(True)}
    for size in ("small", "medium"):
        extension = Path(f"vita/ru/{size}.glyphs").read_bytes()
        leaf = "FONT_MENU_" + size.upper()
        metrics = expected[leaf+".bin"]
        localized[leaf+".bin"] = (525+66).to_bytes(2, "big") + metrics[2:] + extension[2:794]
        texture = expected[leaf+".ntx"]
        h = int.from_bytes(texture[4:6], "little") + int.from_bytes(extension[:2], "little")
        localized[leaf+".ntx"] = texture[:4] + h.to_bytes(2, "little") + texture[6:] + extension[794:]
    for name, data in expected.items():
        verify(name, localized.get(name, data))
        if name in localized:
            assert not reader.ng_raw_size(name.encode(), c.byref(n))
    reader.ng_close()
    assert not reader.ng_has_bad_skybean02() and cache.read_bytes() == original
    print("Passed RU warm boot, both Cyrillic fonts and unchanged cache")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run this test without Python -O")
    Path("tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir="tmp") as d:
        check(Path(d))
