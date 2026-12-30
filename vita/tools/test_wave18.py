"""Check the same worker, dispatch and shader inputs as the Vita build."""
from pathlib import Path
import subprocess
import sys
import tempfile

root=Path(__file__).resolve().parents[2]
(root/"tmp").mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=root/"tmp") as folder:
    d=Path(folder)
    subprocess.run([sys.executable,"vita/prepare.py",d],cwd=root,check=True)
    g=(d/"gles_renderer.h").read_text()
    end=g.index("} GlesVert;")
    (d/"gpu_stream_types.inc").write_text(g[g.rindex("typedef struct {",0,end):end+len("} GlesVert;")])
    assert "clamp(aPos.w + aPos.z, uDepth.z, uDepth.w)" in g
    assert g.index("bbv_join_vertices(sent)") < g.index("glBufferData(",g.index("bbv_start_vertices("))
    jobs=(root/"vita/frame_jobs.h").read_text()
    (d/"jobs.inc").write_text(jobs[jobs.index("#include <stdatomic.h>"):jobs.index("/* Published")]+
        jobs[jobs.index("static int bbv_worker("):jobs.index("static void bbv_stop_jobs(")]+
        jobs[jobs.index("static int bbv_post("):jobs.index("/* dst=NULL")])
    subprocess.run(["cc","-std=c11","-O2","-pthread","-DBBV_MESH","-DBBV_COLLISION","-DBBV_COLLISION_JOBS","-DBBV_GEOMETRY_JOBS","-DBBV_GPU_BIAS",
                    "-Ibuild/recomp/game","-Ivita","-I",d,"vita/tools/test_wave18.c",
                    "-o",d/"test"],cwd=root,check=True)
    subprocess.run([d/"test"],timeout=30,check=True)
