#!/usr/bin/env python3
"""Exercise the actual capture/export code with deterministic Vita API stubs."""
from pathlib import Path
import subprocess
import tempfile
from analyze_vita_profile import read_capture, scheduler, sweep_pairs, report_sweep, draw_pairs, report_draw, report_math
import contextlib
import io

ROOT = Path(__file__).resolve().parents[2]
HEADERS = {
    "psp2/kernel/processmgr.h": """
#include <stdint.h>
uint64_t sceKernelGetProcessTimeWide(void);
""",
    "psp2/kernel/threadmgr.h": """
#include <stdint.h>
typedef struct { unsigned size; uint64_t runClocks;
 int currentCpuId, lastExecutedCpuId, currentCpuAffinityMask, changeCpuCount;
 unsigned threadPreemptCount, intrPreemptCount, threadReleaseCount;
} SceKernelThreadInfo;
typedef struct {
 unsigned size, activeCpuMask;
 struct { uint64_t idleClock; unsigned threadSwitchCount; } cpuInfo[4];
} SceKernelSystemInfo;
int sceKernelGetSystemInfo(SceKernelSystemInfo *);
int sceKernelDelayThread(uint32_t);
int sceKernelGetThreadId(void);
int sceKernelGetThreadInfo(int, SceKernelThreadInfo *);
""",
    "psp2/display.h": "int sceDisplayGetVcount(void);\n",
    "psp2/io/stat.h": """typedef struct {int dummy;} SceIoStat;
int sceIoGetstat(const char *, SceIoStat *);
""",
    "vitaGL.h": """
#include <stdint.h>
#define VGL_MEM_VRAM 1
typedef struct { uint32_t interval_us,draw_calls,indices,layout_hits,layout_misses,
 skipped_programs,skipped_textures,skipped_streams,shader_compiles; } VglFrameProfile;
uint32_t vglMemTotal(int); uint32_t vglMemFree(int);
int vglGetFrameProfile(VglFrameProfile *);
""",
}
TEST = r'''
#include "profile.h"
#include "ngage.h"
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/stat.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/stat.h>
#include <vitaGL.h>
static uint64_t tick;
int sceKernelDelayThread(uint32_t us) { tick+=us+2; return 0; }
uint64_t sceKernelGetProcessTimeWide(void) { return tick; }
int sceKernelGetThreadId(void) { return 1; }
int sceKernelGetThreadInfo(int id,SceKernelThreadInfo *i) { (void)id; i->runClocks=tick+0xfffffff0;
    i->currentCpuId=2; i->currentCpuAffinityMask=0x70000;
    i->changeCpuCount=tick/33334; return 0;
}
int sceKernelGetSystemInfo(SceKernelSystemInfo *s) {
    assert(s->size==sizeof(*s)); s->activeCpuMask=7;
    s->cpuInfo[1].idleClock=0xfffeffff+tick/2;
    s->cpuInfo[1].threadSwitchCount=tick/33334;
    return 0;
}
int sceDisplayGetVcount(void) { return (int)(tick/16); }
int sceIoGetstat(const char *path,SceIoStat *s) { (void)s; return access(path,F_OK); }
uint32_t vglMemTotal(int k) { (void)k; return 128u<<20; }
uint32_t vglMemFree(int k) { (void)k; return 76u<<20; }
int vglGetFrameProfile(VglFrameProfile *v) { v->draw_calls=12; v->indices=900; return 1; }
int vita_replace_file(const char *a,const char *b) { return rename(a,b); }
static void frame(void) { bbv_prof_frame(0xf1234,1,0,100,300,2,2,960,544); }
int main(void) {
    mkdir("ux0:data",0700); mkdir(NGA_ROOT,0700);
    unsigned slot;
    assert(bbv_prof_status(&slot)==BBV_CAPTURE_IDLE);
    bbv_prof_asset("skybean_level01.hgr",100);
    bbv_prof_request(); frame(); assert(bbv_prof_active);
    assert(bbv_prof_status(&slot)==BBV_CAPTURE_RECORD);
    extern unsigned bbv_zero_calls; bbv_zero_calls=1234;
    extern unsigned bbv_batched_calls,bbv_vector_calls,bbv_job_vertices;
    extern unsigned bbv_dot_calls,bbv_mesh_sent,bbv_mesh_uses,bbv_ortho_calls;
    bbv_dot_calls=93; bbv_mesh_sent=135; bbv_mesh_uses=114; bbv_ortho_calls=21;
    extern unsigned bbv_sweep_stats[5];
    for (int j=0;j<5;j++) bbv_sweep_stats[j]=300-j;
    assert(!bbv_collision_start());
    { BBV_SCOPE(BBV_LR_29F8C);
        uint64_t t=bbv_collision_start(); tick+=4; bbv_collision_end(t);
        t=bbv_collision_start(); tick+=6; bbv_collision_end(t);
    }
    bbv_batched_calls=1100; bbv_vector_calls=73; bbv_job_vertices=96;
    { BBV_SCOPE(BBV_29D5C);
        BBV_SCENE_MARK(0x64dd0); tick+=9; BBV_SCENE_MARK(0); tick+=1;
    }
    { BBV_SCOPE(BBV_GEOMETRY); tick+=20;
      { BBV_SCOPE(BBV_TEXTURE); tick+=30; }
      tick+=40; }
    for (unsigned i=0;i<256;i++) BBV_DISPATCH(0x11012344);
    tick+=9;
    for (int i=0;i<256;i++) BBV_DISPATCH(0x11056788);
    extern unsigned bbv_vertex_reuses, bbv_fast_tris;
    bbv_vertex_reuses=78; bbv_fast_tris=39;
    extern unsigned bbv_state_hits,bbv_material_pairs,bbv_triangle_batches;
    bbv_state_hits=7; bbv_material_pairs=8; bbv_triangle_batches=9;
    BBV_UPLOAD_BYTES(64); BBV_WORKER_US(20); BBV_AUDIO_MISSING(3);
    BBV_DISPATCH(0x1234); BBV_DISPATCH(0x5678);
    bbv_prof_delay(29); frame(); assert(access(NGA_ROOT "/profile-0001.csv",F_OK)!=0);
    bbv_prof_pause(); tick+=3000000; frame();
    bbv_prof_request(); tick+=100; frame(); assert(!bbv_prof_active);
    assert(access(NGA_ROOT "/profile-0001.csv",F_OK)==0);
    bbv_prof_request(); frame(); assert(bbv_prof_active);
    extern unsigned bbv_draw_trial,bbv_draw_hits;
    for (int i=0;i<600;i++) {
        assert(!bbv_draw_hits);
        if (bbv_draw_trial==2) bbv_draw_hits=37;
        tick+=33334;
        frame();
    }
    assert(!bbv_draw_trial);
    assert(!bbv_prof_active);
    assert(bbv_prof_status(&slot)==BBV_CAPTURE_SAVED && slot==2);
    assert(access(NGA_ROOT "/profile-0002.csv",F_OK)==0);
    extern unsigned bbv_sweep_trial;
    assert(!bbv_sweep_trial);
    assert(!bbv_prof_should_tick());
    return 0;
}
'''
def main():
    (ROOT / "tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT/"tmp") as td:
        d=Path(td)
        for name, content in HEADERS.items():
            p=d/name; p.parent.mkdir(parents=True,exist_ok=True); p.write_text(content)
        (d/"test.c").write_text(TEST)
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-DNGA_PROFILE","-DBBV_COLLISION_JOBS",
                        "-I",str(d),"-I",str(ROOT/"vita"),str(ROOT/"vita/profile.c"),
                        str(d/"test.c"),"-o",str(d/"test")],check=True)
        subprocess.run([str(d/"test")],cwd=d,check=True)
        a, hot=read_capture(d/"ux0:data/bounce/profile-0001.csv")
        assert len(a)==2 and a[0]["frame_us"]==150 and a[1]["frame_us"]==100
        assert [r["zero_calls"] for r in a]==[1234,0]
        assert not any(r["cpu_mhz"] or r["gpu_mhz"] for r in a)
        assert a[0]["geometry_us"]==60 and a[0]["texture_us"]==30 and a[0]["guest_other_us"]==40
        assert a[0]["collision_us"]==a[0]["lr29_29f8c_us"]==10
        assert a[0]["collision_peak_us"]==6 and a[0]["collision_calls"]==2
        assert a[0]["gap_count"]==2 and a[0]["gap_first"]==0x1234 and a[0]["gap_last"]==0x5678
        assert a[0]["other_gap_us"]==31 and a[0]["other_from"]==0x11056788
        assert a[0]["other_to"]==0 and a[1]["other_gap_us"]==100
        for j,k in enumerate(("sweep_total","sweep_skipped","sweep_queued","sweep_worker","faces_native")):
            assert a[0][k]==300-j and not a[1][k]
        assert a[0]["scene_longest_us"]==9 and a[0]["scene_target"]==0x64dd0
        for k,v in (("batched_calls",1100),("vector_calls",73),("job_vertices",96),
                    ("dot_calls",93),("mesh_sent",135),("mesh_uses",114),("ortho_calls",21)):
            assert a[0][k]==v and a[1][k]==0
        assert a[0]["vertex_reuses"]==78 and a[0]["fast_tris"]==39
        for j,key in enumerate(("state_hits","material_pairs","triangle_batches"),7):
            assert a[0][key]==j and a[1][key]==0
        assert a[0]["upload_bytes"]==64 and a[0]["audio_missing_samples"]==3 and a[0]["worker_sum_us"]==20
        assert a[0]["level"]=="skybean_level01.hgr" and hot[0x11012344]==1
        assert a[0]["sleep_elapsed_us"]==31 and a[0]["sleep_request_us"]==29 and a[1]["sleep_calls"]==0
        assert [r["capture_tick"] for r in a]==[1,3]
        out=io.StringIO()
        with contextlib.redirect_stdout(out):
            scheduler(a)
        assert "run/wall" not in out.getvalue()
        b, _=read_capture(d/"ux0:data/bounce/profile-0002.csv")
        assert all(r["fast_tris"]==r["vertex_reuses"]==0 for r in b)
        assert [row["sweep_trial"] for row in b]==[1,2,2,1]*150
        assert not sweep_pairs(a) and not sweep_pairs(b)
        demo=[dict(r,sweep_total=240,collision_calls=10,sweep_queued=120*(r["sweep_trial"]==2),
                   collision_us=2000-(r["sweep_trial"]==2)*100) for r in b]
        assert len(sweep_pairs(demo))==300
        assert all(x["sweep_trial"]==1 and y["sweep_trial"]==2 for x,y in sweep_pairs(demo))
        demo[2]["sweep_total"]=120
        demo[5]["scene"]="other"
        demo[6]["sweep_queued"]=0
        assert len(sweep_pairs(demo[1:]))==297
        out=io.StringIO()
        with contextlib.redirect_stdout(out):
            report_sweep(demo)
        assert "-0.100 ms" in out.getvalue() and "298 adjacent matched pairs" in out.getvalue()
        assert len(b)==600 and all(r["frame_us"]==33334 for r in b)
        out=io.StringIO()
        with contextlib.redirect_stdout(out):
            scheduler(b)
        assert "100.00% over 599" in out.getvalue()
        assert "CPU1 system idle estimate 50.00%, switches=599" in out.getvalue()
        assert "migrations=599" in out.getvalue() and "{2: 599}" in out.getvalue()
        assert not any(r["draw_trial"] for r in b)
        # Build the default profiling mode separately. No concurrent
        # affinity or collision trial may be running during this one.
        trial=d/"draw"
        trial.mkdir()
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-DNGA_PROFILE",
                        "-I",str(d),"-I",str(ROOT/"vita"),str(ROOT/"vita/profile.c"),
                        str(d/"test.c"),"-o",str(trial/"test")],check=True)
        subprocess.run([str(trial/"test")],cwd=trial,check=True)
        raw,_=read_capture(trial/"ux0:data/bounce/profile-0002.csv")
        assert [r["draw_trial"] for r in raw]==[0]*32+[1,2,2,1]*142
        assert all(r["draw_hits"]==37*(r["draw_trial"]==2) for r in raw)
        example=[dict(r,fast_tris=60,tris=64,flux_valid=1,shader_compiles=0,
                      geometry_us=2000-150*(r["draw_trial"]==2)) for r in raw]
        assert len(draw_pairs(example))==284
        example[32]["level"]="other"
        example[36]["fast_tris"]=35
        example[42]["asset_calls"]=1
        assert len(draw_pairs(example[:-1]))==276
        out=io.StringIO()
        with contextlib.redirect_stdout(out):
            report_draw(example)
        assert "278 matched pairs" in out.getvalue() and "-0.150 ms" in out.getvalue()
        math=d/"math24"
        math.mkdir()
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-DNGA_PROFILE","-DBBV_MATH24",
                        "-I",str(d),"-I",str(ROOT/"vita"),str(ROOT/"vita/profile.c"),
                        str(d/"test.c"),"-o",str(math/"test")],check=True)
        subprocess.run([str(math/"test")],cwd=math,check=True)
        raw,_=read_capture(math/"ux0:data/bounce/profile-0002.csv")
        assert [r["math_trial"] for r in raw]==[0]*32+[1,2,2,1]*142
        assert not any(r["draw_trial"] for r in raw)
        demo=[dict(r,fast_tris=60,tris=64,flux_valid=1,shader_compiles=0,
                   lr29_29f3c_us=2000-140*(r["math_trial"]==2)) for r in raw]
        assert len(draw_pairs(demo,"math_trial"))==284
        demo[32]["sweep_total"]=80
        demo[38]["draw_trial"]=1
        assert len(draw_pairs(demo,"math_trial"))==280
        out=io.StringIO()
        with contextlib.redirect_stdout(out):
            report_math(demo)
        assert "-0.140 ms" in out.getvalue()
        print("PASS: exact exclusive times, nested scopes, pause exclusion, dispatch, audio, manual and automatic export")
if __name__=="__main__":
    main()
