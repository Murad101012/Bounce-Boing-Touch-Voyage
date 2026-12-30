"""Compare production scalar slices against a reference with random boundaries."""
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
import sys
with tempfile.TemporaryDirectory() as runtime:
    subprocess.run([sys.executable, root / "vita/prepare.py", runtime], check=True)
    src = (Path(runtime) / "gles_renderer.h").read_text()
def function(name):
    i = src.index(name)
    return src[i:src.index('\n}', i)+2]

test = """
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include <stdlib.h>
#define GLES_SENTINEL 1
""" + function("static inline uint32_t gles_rgb565") + "\n" + function("static inline uint32_t gles_skip_empty") + "\n" + function("static inline float bbv_channel") + r"""
#include "overlay_span.h"
int main(void) {
    for (unsigned i=0;i<256;i++) assert(bbv_channel(i)==(float)i/255.0f);
    uint16_t src[2050],prev[2050],copy[2050];
    uint32_t dst[2050];
    for (unsigned pass=0;pass<10000;pass++) {
        unsigned n=1+rand()%2048, first=pass%2;
        unsigned visible=0, dirty=0;
        uint16_t clear=pass%3 ? 0 : 0xefff;
        for(unsigned i=first;i<first+n;i++) {
            src[i]=pass%4==0?1:pass%4==1?clear:(uint16_t)rand();
            prev[i]=pass%5?src[i]:(uint16_t)rand();
            dst[i]=prev[i]==1?0:gles_rgb565_to_rgba8888(prev[i],255);
            visible|=src[i]!=1;
            dirty|=src[i]!=prev[i];
            copy[i]=src[i];
        }
        int valid=pass%7!=0;
        unsigned flags=bbv_overlay_span(src+first,prev+first,dst+first,n,valid);
        assert(flags==(visible|((!valid||dirty)<<8)));
        int filled=bbv_clear_span(copy+first,n,clear);
        for(unsigned i=first;i<first+n;i++) {
            assert(prev[i]==src[i]);
            assert(dst[i]==(src[i]==1?0:gles_rgb565_to_rgba8888(src[i],255)));
            if(filled) assert(src[i]==clear && copy[i]==1);
            else assert(copy[i]==src[i]);
        }
    }
}
"""
with tempfile.TemporaryDirectory() as d:
    exe = Path(d)/'test'
    subprocess.run(['cc','-O2','-D__vita__','-U__ARM_NEON','-I',str(root/'vita'),
                    '-x','c','-','-o',str(exe)],input=test,text=True,check=True)
    subprocess.run([exe],check=True)
print('PASS: 10000 slices and 256 channel values')
