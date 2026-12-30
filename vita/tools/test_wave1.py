"""Compare shader input bytes and the generated vertex tag-hit call contract."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/'vita'))
from vertex_reuse import transform

os.chdir(ROOT)
Path("tmp").mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=ROOT/"tmp") as td:
    work = Path(td)
    subprocess.run([sys.executable, "vita/prepare.py", work], check=True)
    text = (work/"gles_renderer.h").read_text()
    vert = text.index("} GlesVert;")
    (work/"gpu_stream_types.inc").write_text(text[text.rindex("typedef struct {",0,vert):vert+len("} GlesVert;")])
    # Compile the general renderer path itself as the reference. The optimized
    # emitter must match every shader attribute and the overlay threshold.
    begin = text.index("/* Ensure all 3 vertices of a triangle")
    end = text.index("            continue;\n        }", begin)
    (work/"renderer.inc").write_text(text[begin:end]+"return 1;\n}\nreturn 0;\n")
    # Use an actual generated call with a full spill. The second call has a
    # partial spill, so a stale r4 or SP after the first hit is observable.
    src = Path("build/recomp/game/code027.c").read_text()
    body = transform(src)
    begin = body.index("    reg14_ = 0x000A3794u; reg15_")
    end = body.index("L_000A3794:", begin)
    (work/"call.inc").write_text(body[begin:end])
    subprocess.run(["cc","-O2","-std=c11","-D__vita__","-ffp-contract=off","-fno-strict-aliasing",
                    "-Ibuild/recomp/game","-Ivita","-I",work,("vita/tools/bench_wave1.c" if "--bench" in sys.argv else "vita/tools/test_wave1.c"),
                    "-lm","-o",work/"test"],check=True)
    subprocess.run([work/"test"],check=True)
