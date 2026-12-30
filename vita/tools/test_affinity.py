"""Host test for the optional Vita scheduler trial and CSV analyzer."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory
from analyze_vita_profile import affinity_comparison, read_capture
from test_vita_profile import ROOT, HEADERS, TEST

headers = dict(HEADERS)
headers["psp2/kernel/cpu.h"] = """
#define SCE_KERNEL_CPU_MASK_USER_ALL 0x70000
#define SCE_KERNEL_CPU_MASK_USER_0 0x10000
int sceKernelChangeThreadCpuAffinityMask(int, int);
int sceKernelGetThreadCpuAffinityMask(int);
"""
fixture = TEST[:TEST.index("int main(void)")].replace(
    "static uint64_t tick;", """static uint64_t tick;
static int mask=0x70000, failure;
int sceKernelGetThreadCpuAffinityMask(int id) { assert(id==1); return mask; }
int sceKernelChangeThreadCpuAffinityMask(int id,int next) {
    assert(id==1);
    if (failure==next) { failure=0; return -1; }
    mask=next;
    return 0;
}""").replace("i->currentCpuId=2; i->currentCpuAffinityMask=0x70000;",
              "i->currentCpuId=mask==0x10000?0:2; i->currentCpuAffinityMask=mask;")
fixture += r"""
static void capture(unsigned n, int pause) {
    bbv_prof_request(); frame();
    for(unsigned i=0; i<n; i++) {
        if (i==n-1 && n<600) {
            if (pause) bbv_prof_pause(); else bbv_prof_request();
        }
        tick+=mask==0x10000 ? 24000 : 25000;
        frame();
    }
    assert(!bbv_prof_active);
}
int main(void) {
    mkdir("ux0:data",0700); mkdir(NGA_ROOT,0700);
    capture(600,0); assert(mask==0x70000);
    capture(75,0); assert(mask==0x70000);
    capture(75,1); assert(mask==0x70000);
    failure=0x10000;
    capture(90,0); assert(mask==0x70000);
    mask=0x60000;
    capture(90,0); assert(mask==0x60000);
    mask=0x70000; failure=0x70000;
    capture(75,0); assert(mask==0x70000);
    return 0;
}
"""

def report(rows):
    out=StringIO()
    with redirect_stdout(out):
        affinity_comparison(rows)
    return out.getvalue()

def main():
    (ROOT/"tmp").mkdir(exist_ok=True)
    with TemporaryDirectory(dir=ROOT/"tmp") as path:
        d=Path(path)
        for name,data in headers.items():
            p=d/name
            p.parent.mkdir(parents=True,exist_ok=True)
            p.write_text(data)
        (d/"trial.c").write_text(fixture)
        run(["cc","-std=c11","-Wall","-Wextra","-Werror","-DNGA_PROFILE",
             "-DBBV_AFFINITY_TEST","-I",d,"-I",ROOT/"vita",ROOT/"vita/profile.c",
             d/"trial.c","-o",d/"trial"],check=True)
        run([d/"trial"],cwd=d,check=True)
        captures=[read_capture(d/f"ux0:data/bounce/profile-{i:04d}.csv")[0] for i in range(1,7)]
        rows=captures[0]
        result=report(rows)
        assert "n=270" in result and "-1.000 ms" in result and "6/6" in result, result
        assert "incomplete" in report(captures[1]) and "incomplete" in report(captures[2])
        for group in captures[3:5]:
            assert "invalid" in report(group)
        for field in ("main_core","affinity_mask","scene","fps_mode","capture_tick"):
            changed=[r.copy() for r in rows]
            changed[60][field]=-1
            assert "CPU0 faster" not in report(changed)
        for r in rows:
            if r["affinity_trial"]==2:
                r["tris"]*=2
        assert "Too few" in report(rows)
        print("PASS paired timings, mask verification, manual stop, pause, API errors and restoration")

if __name__=="__main__":
    main()
