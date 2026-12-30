/* Compare against the ARM lift, including scratch words, return state,
 * page crossings, in-place expansion and partial instruction budgets. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "recomp.h"
#define BBV_DIRECT_IMPORTS
#include "fast_math.c"
#include "scene_scan.h"
int hle_plugin_object(void) { abort(); }
static uint8_t *pages[1<<20], ram[5<<20];
static int allowed;
int bbv_reserve_material(void) { return allowed; }

/* Compare a fused A3790 group with three independent projection calls.
 * Include cached vertices, duplicate indices and both clip outcomes. */
static void test_batch(Context c) {
    uint8_t *m=ram+0x40004, *pool=ram+0x50000, *sp=ram+0x70a00;
    uint8_t initial[96], stack[104], vertices[96], final[104];
    c.r[4]=0x40000; c.r[13]=0x70a00;
    m[131]=12; ram[c.r[4]+130]=45;
    for (unsigned n=0;n<10000;n++) {
        for (unsigned i=0;i<9;i++) store32(ram+0x60000+4*i,rand()%65536-32768);
        store32(m+12,0x60000);
        for (unsigned i=0;i<12;i++) store32(m+72+4*i,(rand()%131072)-65536);
        store32(m+116,(n&1) ? -(rand()%4000000) : 1+rand()%4000000);
        store32(m+152,3000000); store32(m+148,1000);
        memset(pool,0x55,96);
        memset(sp-64,0,104);
        for (unsigned i=0;i<3;i++) {
            uint16_t id=(n%4==0 ? 0 : i);
            memcpy(sp+20+2*i,&id,2);
            c.r[6+i]=0x50000u+32*id;
            if (n&(2u<<i)) store32(pool+32*i+16,i|(45u<<16));
        }
        store32(sp,c.r[6]); store32(sp+4,c.r[13]+32); store32(sp+8,c.r[13]+28);
        sp[32]=255;
        c.r[0]=c.r[4]; c.r[1]=c.r[4]+4; c.r[2]=0; c.r[3]=45u<<16;
        c.r[14]=0xa3794u; c.r[15]=0xd30fcu; c.budget=744;
        Context a=c,b=c;
        memcpy(initial,pool,96); memcpy(stack,sp-64,104);
        bbv_project_triangle(&a);
        memcpy(vertices,pool,96); memcpy(final,sp-64,104);
        memcpy(pool,initial,96); memcpy(sp-64,stack,104);
        __wrap_f_000D30FC(&b);
        for (unsigned i=1;i<=2;i++) {
            b.budget-=12;
            b.r[0]=b.r[4]; b.r[1]=b.r[4]+4;
            b.r[2]=mem_read16(&b,b.r[13]+20+2*i);
            b.r[3]=b.r[2]|((uint32_t)ram[b.r[4]+130]<<16);
            store32(sp+4,b.r[13]+32); store32(sp+8,b.r[13]+28);
            store32(sp,b.r[6+i]);
            b.r[14]=i==1 ? 0xa37c4u : 0xa37f4u;
            b.r[15]=0xd30fcu;
            __wrap_f_000D30FC(&b);
        }
        assert(!memcmp(&a,&b,sizeof a));
        assert(!memcmp(vertices,pool,96) && !memcmp(final,sp-64,104));
    }
    puts("PASS 10000 projection groups with cached, duplicate and clipped vertices");
}

int main(void) {
    for (unsigned i=0;i<sizeof(ram)/4096;i++) pages[i]=ram+4096*i;
    Context c={0};
    c.read_pages=c.write_pages=pages;
    test_batch(c);
    for (unsigned i=0;i<16000;i++) {
        Context a=c;
        for (int j=0;j<16;j++) a.r[j]=rand();
        uint32_t base=0x40fc0;
        for (int j=0;j<192;j++) ram[base+j]=rand();
        uint8_t before[192],after[192],stack[8];
        memcpy(before,ram+base,192);
        a.r[0]=base+(i%4)*16;
        a.r[1]=base+((i/4)%5)*16;
        a.r[13]=0x80000;
        a.r[14]=0x10000u+(i&3);
        a.r[15]=0x78808;
        a.budget=(i%7==0) ? i%203 : 203+(i%20);
        Context b=a;
        memset(ram+0x7fff8,0,8);
        __wrap_f_00078808(&a);
        memcpy(after,ram+base,192);
        memcpy(stack,ram+0x7fff8,8);
        memcpy(ram+base,before,192);
        memset(ram+0x7fff8,0,8);
        __real_f_00078808(&b);
        assert(!memcmp(&a,&b,sizeof a));
        assert(!memcmp(after,ram+base,192));
        assert(!memcmp(stack,ram+0x7fff8,8));
    }
    const uint32_t sp=0x19000, src=0x30fc0;
    store32(ram+0x65580,0x400230);
    store32(ram+0x400234,0x10000);
    store32(ram+0x101a4,0x20000);
    store32(ram+sp+60,0x18000);
    store32(ram+0x18000,2);
    store32(ram+0x20008,src);
    memset(ram+src,'x',100);
    for (unsigned n=0;n<100;n++) {
        ram[src+n]=10;
        assert(bbv_comment_prefix(&c,sp,0,100,5000)==(n<64?n:63));
        ram[src+n]='x';
    }
    assert(!bbv_comment_prefix(&c,sp,0,100,43));
    store32(ram+0x20008,sp-4);
    assert(!bbv_comment_prefix(&c,sp,0,100,5000));
    store32(ram+0x20008,src);
    store32(ram+0x400234,0);
    assert(!bbv_comment_prefix(&c,sp,0,100,5000));
    store32(ram+120,128); store32(ram+132,256); store32(ram+256,1024);
    store32(ram+1184,0x7ce10); store32(ram+384,512);
    store32(ram+512,2048); store32(ram+2152,0x7dabc);
    store32(ram+528,768); store32(ram+784,42);
    uint32_t obj,mat,val;
    assert(!bbv_material_pair(&c,0,1,&obj,&mat,&val));
    allowed=1;
    assert(bbv_material_pair(&c,0,1,&obj,&mat,&val));
    assert(obj==256 && mat==512 && val==42);
    store32(ram+2152,0x7dabd);
    assert(!bbv_material_pair(&c,0,1,&obj,&mat,&val));
    puts("PASS 16000 matrix expansions, text bounds, material dispatch guards");
}
