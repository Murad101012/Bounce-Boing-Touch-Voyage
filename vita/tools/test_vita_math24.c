/* Differential check of complete CPU state, scratch writes and live output. */
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include "math24.h"
#include "functions.h"
#include "fast_math.c"
int hle_plugin_object(void) { abort(); }
static unsigned char ram[16384], orig[16384], result[16384],*pages[4];
static uint32_t split_read(Context *c,uint32_t addr) {
    (void)c; assert(addr<=sizeof(ram)-4); return load32(ram+addr);
}
static Host host={.read32=split_read};
static int run(Context *c,int k) {
    return !k ? bbv_matrix3(c) : bbv_rows(c,k==2);
}
int main(void) {
    for(unsigned i=0;i<4;i++) pages[i]=ram+4096*i;
    Code ref[]={f_000716C4,f_0007820C,f_0007B644};
    unsigned pc[]={0x716c4,0x7820c,0x7b644},cost[]={226,70,205};
    for(int k=0;k<3;k++) for(int n=0;n<10000;n++) {
        Context a={.host=&host};
        a.read_pages=a.write_pages=pages;
        for(int i=0;i<16;i++) a.r[i]=rand();
        a.n=n&1;a.z=n>>1&1;a.c=n>>2&1;a.v=n>>3&1;
        a.r[0]=64;a.r[1]=4200;a.r[2]=8312;a.r[13]=16000;
        if(n%3==1 && k<2) a.r[k?2:0]=a.r[1];
        if(n%3==2 && k<2) a.r[k?2:0]=a.r[k?0:2]+4;
        a.r[14]=0x8290+(n%4);a.r[15]=pc[k];a.budget=cost[k]+n%11;
        for(int i=0;i<4;i++) for(int j=0;j<256;j+=4) {
            float v=(rand()%200001-100000)/117.f;
            memcpy(ram+4096*i+j,&v,4);
        }
        memset(ram+15872,0xb7,128);
        memcpy(orig,ram,sizeof ram);
        Context b=a,initial=a;
        assert(run(&a,k));
        memcpy(result,ram,sizeof ram);memcpy(ram,orig,sizeof ram);
        ref[k](&b);
        if (memcmp(&a,&b,sizeof a) || memcmp(result,ram,sizeof ram)) {
            printf("mismatch %x case %d budget %d %d\n",pc[k],n,a.budget,b.budget);
            for (int i=0;i<16;i++) if (a.r[i]!=b.r[i])
                printf("r%d %x %x\n",i,a.r[i],b.r[i]);
            for (int i=0;i<16384;i+=4) if(load32(ram+i)!=load32(result+i))
                printf("memory %d %x %x\n",i,load32(ram+i),load32(result+i));
            return 1;
        }
        a=initial;a.thumb=0;a.budget=cost[k]-1;
        assert(!run(&a,k));a.budget++;a.thumb=1;assert(!run(&a,k));
        a.thumb=0;a.r[13]=4098;assert(!run(&a,k));
    }
    Code getter[]={f_000D2900,f_000D290C,f_000D2BF8};
    unsigned gp[]={0xd2900,0xd290c,0xd2bf8};
    for (int k=0;k<3;k++) for (int n=0;n<4096;n++) {
        Context a={.host=&host};
        a.read_pages=a.write_pages=pages;
        for(int i=0;i<16;i++) a.r[i]=rand();
        a.n=n&1;a.z=n>>1&1;a.c=n>>2&1;a.v=n>>3&1;
        a.r[0]=n; a.r[1]=n%64; a.r[15]=gp[k]; a.budget=3;
        store32(ram+n+104,8189);
        store32(ram+n+108,rand());
        store32(ram+8189+4*a.r[1],rand());
        Context b=a;
        bbv_scene_get(&a);
        getter[k](&b);
        assert(!memcmp(&a,&b,sizeof a));
    }
    puts("PASS 12288 scene getter calls");
    puts("PASS 30000 matrix calls, mixed aliases, ARM/Thumb returns, partial budget and split stack");
}
