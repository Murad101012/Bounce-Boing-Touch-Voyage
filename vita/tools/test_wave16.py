"""Exercise private ARM transforms and the RGBA upload decision on a host."""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "vita"))
from wave16 import transform

game = root / "build/recomp/game"
src = game / "code027.c"
original = src.read_text()
fast = transform(src)
assert fast.count("bbv_triangle_args(") == 1
assert transform(game / "code003.c").count("float result = ") == 171

def kernel(name, text):
    start = text.index("\n", text.index("    BLOCK_TO(0x000A3708u, 35,"))
    end = text.index("    /* 000A3790 ", start)
    return ("static void " + name + "(Context *ctx) {\n" +
            "".join(f"uint32_t reg{i}_=ctx->r[{i}];\n" for i in range(14)) +
            text[start:end] +
            "".join(f"ctx->r[{i}]=reg{i}_;\n" for i in range(14)) + "}\n")

test = r'''
#include "recomp.h"
#include "wave16.h"
#include <assert.h>
#include <stdlib.h>
enum { GL_TEXTURE_2D, GL_RGBA, GL_UNSIGNED_BYTE, GL_TEXTURE_MIN_FILTER,
       GL_TEXTURE_MAG_FILTER, GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE };
typedef int GLint;
static int full, sub, params;
static const void *data;
#define glTexImage2D(t,l,f,w,h,b,p,q,x) (full++,data=(x))
#define glTexSubImage2D(t,l,a,b,w,h,p,q,x) (sub++,data=(x))
#define glTexParameteri(t,p,v) ((void)(v),params++)
#include "stream_upload.h"
''' + kernel("baseline", original) + kernel("optimized", fast) + r'''
int main(void) {
    unsigned char a[4096], b[4096];
    uint8_t *pa[]={a}, *pb[]={b};
    Context ref={.read_pages=pa,.write_pages=pa};
    Context opt={.read_pages=pb,.write_pages=pb};
    for (int i=0;i<12000;i++) {
        for (unsigned j=0;j<4096;j+=4) store32(a+j,rand());
        ref.r[4]=128; ref.r[13]=3000;
        if (i%3==1) ref.r[13]=128; /* alias mesh */
        store32(a+152,1024);
        if (i%3==2) ref.r[13]=1024+a[271]; /* alias indices */
        memcpy(opt.r,ref.r,sizeof ref.r);
        memcpy(b,a,sizeof a);
        baseline(&ref); optimized(&opt);
        assert(!memcmp(a,b,sizeof a) && !memcmp(ref.r,opt.r,sizeof ref.r));
    }
    uint32_t args[8];
#define TRY(base,sp) bbv_triangle_args(&ref,base,sp,args,args+1,args+2,args+3,args+4,args+5,args+6,args+7)
    assert(!TRY(3900,3000) && !TRY(128,4080));
    store32(a+152,4095); a[271]=0;
    assert(!TRY(128,3000));
    BbvUploadHistory h={0};
    bbv_upload_frame(&h,1,424,240,a,1,0);
    bbv_upload_frame(&h,2,424,240,b,0,0);
    assert(data==b);
    bbv_upload_frame(&h,4,424,240,a,0,0);
    bbv_upload_frame(&h,5,64,64,b,0,0);
    bbv_upload_frame(&h,6,64,64,a,0,0);
#ifdef BBV_NO_STREAM_REPLACE
    assert(full==1 && sub==4);
#else
    assert(full==2 && sub==3);
#endif
    assert(params==4*full && data==a);
}
'''
(root / "tmp").mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=root/"tmp") as td:
    output = Path(td)/"wave16"
    changed = Path(td)/src.name
    changed.write_text(original.replace("000A3708 E3A000FF", "000A3708 CHANGED"))
    assert "bbv_triangle_args(" not in transform(changed)
    for flags in ([], ["-DBBV_NO_STREAM_REPLACE"]):
        subprocess.run(["cc", "-std=c11", "-O2", "-I", game, "-I", root/"vita",
                        *flags, "-x", "c", "-", "-o", output], input=test,
                       text=True, check=True)
        subprocess.run([output], check=True)
print("PASS 171 math sites, 12000 triangle setups, drift, page guards and both upload modes")
