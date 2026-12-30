#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include "recomp.h"
#include "fast_math.c"
int hle_plugin_object(void) { abort(); }
static uint8_t ram[8192], before[8192], result[8192];
static uint8_t *pages[]={ram,ram+4096};
int main(void) {
    for (unsigned n=0;n<12000;n++) {
        Context a={0};
        a.read_pages=a.write_pages=pages;
        a.budget=((n&1)?24:32)+((n/2)%4)-1; a.depth=n%3;
        for (int k=0;k<16;k++) a.r[k]=rand();
        a.r[1]=100;
        a.r[0]=(n%3==0)?100:240;
        a.r[13]=6000; a.r[14]=0x8000+(n%5==0);
        a.r[15]=(n&1)?0xd1a7c:0xd1ac8;
        a.n=n&1; a.z=(n>>1)&1; a.c=(n>>2)&1; a.v=(n>>3)&1;
        for (int k=0;k<4;k++) {
            float x=(rand()%1000000-500000)/123.f, y=(rand()%1000000-500000)/111.f;
            memcpy(ram+100+4*k,&x,4); memcpy(ram+240+4*k,&y,4);
        }
        Context b=a;
        memcpy(before,ram,sizeof ram);
        if (n&1) __wrap_f_000D1A7C(&a); else __wrap_f_000D1AC8(&a);
        memcpy(result,ram,sizeof ram);
        memcpy(ram,before,sizeof ram);
        if (n&1) __real_f_000D1A7C(&b); else __real_f_000D1AC8(&b);
        assert(!memcmp(&a,&b,sizeof a) && !memcmp(result,ram,sizeof ram));
    }
    puts("PASS 12000 3D/4D dot products, short budgets, Thumb returns and guest spills");
}
