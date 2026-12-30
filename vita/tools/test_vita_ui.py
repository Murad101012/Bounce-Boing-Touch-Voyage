#!/usr/bin/env python3
"""Run staged Vita overlay code with a mock texture upload and GL batch."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from vita_ui import emit, labels

root = Path(__file__).resolve().parents[2]
os.chdir(root)
sys.path.insert(0, str(root / "vita"))
from locale_table import expand

def slice_to(src, start, end):
    a = src.index(start)
    return src[a:src.index(end, a)]

def main():
    (root / "tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=root / "tmp") as folder:
        d = Path(folder)
        subprocess.run([sys.executable, "vita/prepare.py", d], check=True)
        emit(labels(), d)
        src = (d / "harness.c").read_text()
        gl = (d / "gles_renderer.h").read_text()
        buttons = slice_to(src, '#include "ui/language.h"', "static int nga_in_all_levels_hook")
        buttons = buttons.replace('#include "ui/language.h"\n#endif', '#include "ui/language.h"')
        keys = sorted(set(re.findall("SDL_GAMEPAD_BUTTON_[A-Z_]+", buttons)))
        (d / "staged.inc").write_text(
            "enum { " + ", ".join(keys) + " };\n" + buttons +
            slice_to(gl, '#include "ui/atlas.h"', 'static void gles_ui_flush(void) {').replace(
                '#include "ui/atlas.h"\n#endif', '#include "ui/atlas.h"') +
            'static void gles_ui_flush(void);\n' +
            slice_to(src, '#ifdef NGA_RU\n#include "ru_ui.h"', 'static void nga_apply_gfx_mode('))
        code = Path('build/recomp/game/code012.c').read_text()
        adapted = expand(code)
        assert '0x00000198u' in adapted and '0x00000066u' in adapted
        try:
            expand(adapted)
            raise AssertionError("accepted an already edited guest")
        except ValueError:
            pass
        subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-I", d, "-Ivita", "vita/tools/test_vita_ui.c", "-lm", "-o", d/"test"], check=True)
        subprocess.run([d/"test"], check=True, cwd=d)

if __name__ == "__main__":
    main()
