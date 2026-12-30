"""Compare the two paths of the staged Vita triangle submitter on a host."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
(root/'tmp').mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=root/'tmp') as folder:
    d = Path(folder)
    subprocess.run([sys.executable, root/'vita/prepare.py', d], check=True)
    s = (d/'gles_renderer.h').read_text()
    def between(a, b):
        start=s.index(a)
        return s[start:s.index(b,start)]
    # Exercise live first-slot and hint lookups. Simulate a texture upload
    # only after a miss. Stop at fallback to avoid mocking a GL driver.
    pieces=[between('/* Vertex batching */','static char gles_renderer_name'),
            between('#define GLES_MAX_VERTS','static GLuint gles_vbos'),
            between('/* Tracked GL batch state */','static uint32_t gles_tex_tick;'),
            'static uint32_t gles_tex_tick;',
            '#include "gpu_stream.h"',
            between('static uint32_t gles_tex_hash_frame', '    for (int i = 0; i < GLES_TEX_CACHE_SIZE; i++)'),
            """
    bbv_tex_slot=key%GLES_TEX_CACHE_SIZE;
    GlesTexEntry *entry=&gles_tex_cache[bbv_tex_slot];
    *entry=(GlesTexEntry){tex_data,palette,tw,th,is_8bit,colorkey,want_lin,0,tex_data,gles_tex_tick};
    gles_tex_cache_frame[bbv_tex_slot]=gles_tex_hash_frame;
    hints[key]=bbv_tex_slot;
    return tex_data;
}
""",between('#if defined(__vita__) && !defined(BBV_NO_DRAW_RUN)', '        /* A mixed draw ends'),
        '#endif\n        ++fallback;\n    }\n}']
    (d/'submit.inc').write_text('\n'.join(pieces))
    subprocess.run([os.getenv('CC','cc'),'-O2','-ffp-contract=off','-fno-strict-aliasing',
                    '-I',root/'build/recomp/game','-I',root/'vita','-I',d,
                    root/'vita/tools/test_draw_run.c','-o',d/'test','-lm'],check=True)
    subprocess.run([d/'test', *sys.argv[1:]],check=True)
