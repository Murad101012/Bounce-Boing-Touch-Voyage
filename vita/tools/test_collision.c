#include "collision.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
extern void before(Context *),after(Context *);
int hle_plugin_object(void) { abort(); }
static uint8_t ram[1<<20],*pages[1<<20],initial[1024],expected[1024];
static unsigned pump,jobs,native;
static void (*deferred)(void);
static int mode;
int bbv_mesh_available(void) { return !deferred && mode!=0; }
int bbv_mesh_submit(void (*task)(void)) {
    if (mode==1) return 0;
    if (mode==2) deferred=task;
    else task();
    jobs++;
    return 1;
}
int bbv_reserve_i2f(Context *c) {
    (void)c;
    if ((pump&65535)>65535-9) return 0;
    pump+=9; native++; return 1;
}
static void i2f(Context *c) {
    float f=(float)(int32_t)c->r[0];
    memcpy(c->r,&f,4);
    pump++;
    c->r[15]=c->r[14];
}
static Code lookup(Context *c,uint32_t pc) {
    (void)c;
    assert(pc==0x700003c8);
    return i2f;
}
static Host host={.lookup=lookup};
enum { SP=0x2000+128, FACES=0x4000, POINTS=0x5000, BOUNDS=0x6dc0 };

static void compare(Context c,unsigned initial_pump) {
    Context a=c,b=c;
    memcpy(initial,ram+SP-64,sizeof initial);
    pump=initial_pump; before(&a); unsigned want=pump;
    memcpy(expected,ram+SP-64,sizeof expected);
    memcpy(ram+SP-64,initial,sizeof initial);
    pump=initial_pump; after(&b);
    if (a.exit!=EXIT_BUDGET || memcmp(&a,&b,sizeof a)) {
        fprintf(stderr,"start=%x budget=%d pump=%u native=%u mode=%d, exit %d / %d budget %d / %d flags %u%u%u%u / %u%u%u%u\n",
            c.r[15],c.budget,initial_pump,native,mode,a.exit,b.exit,a.budget,b.budget,
            a.n,a.z,a.c,a.v,b.n,b.z,b.c,b.v);
        for (int k=0;k<16;k++) if (a.r[k]!=b.r[k])
            fprintf(stderr,"r%d %08x / %08x\n",k,a.r[k],b.r[k]);
        abort();
    }
    assert(want==pump && !memcmp(expected,ram+SP-64,sizeof expected));
}
int main(void) {
    for (int i=0;i<256;i++) pages[i]=ram+4096*i;
    store32(ram+0xcc520,0x700003c8);
    store32(ram+0x20c30,0x55555556);
    Context c={.read_pages=pages,.write_pages=pages,.host=&host};
    for (int t=0;t<12000;t++) {
        for (int i=0;i<16;i++) c.r[i]=rand();
        c.r[13]=SP; c.r[5]=3*(rand()%80); c.r[6]=POINTS;
        c.r[15]=0x20504; c.budget=t%3 ? 154 : rand()%154;
        c.n=t&1; c.z=t>>1&1; c.c=t>>2&1; c.v=t>>3&1;
        memset(ram+SP-64,t,1024);
        store32(ram+SP+176,FACES);
        for (unsigned i=0;i<3;i++) {
            uint16_t id=rand()%64;
            memcpy(ram+FACES+c.r[5]*2+i*2,&id,2);
            for (unsigned j=0;j<6;j++) ram[POINTS+id*6+j]=rand();
        }
        compare(c,65535-rand()%25);
    }
    assert(native>4000);
    for (int t=0;t<5000;t++) {
        mode=t%4;
        unsigned n=96+rand()%128;
        c.r[15]=0x20444; c.r[5]=0; c.r[9]=n*3;
        store32(ram+SP+172,BOUNDS);
        memset(ram+SP+184,0,40);
        store32(ram+SP+288,0);
        store32(ram+SP+192,-65536);
        unsigned cost=0;
        for (unsigned j=0;j<n;j++) {
            uint8_t *s=ram+BOUNDS+j*12;
            int16_t x=rand()%30000+1, y=0;
            unsigned variant=rand()%3;
            unsigned radius=rand()%(unsigned)x;
            if (variant!=0) x=-x;
            if (variant==2) { y=200; radius=0; }
            memcpy(s,&x,2); memcpy(s+2,&y,2);
            store32(s+8,radius);
            cost+=variant==1 ? 116 : 43;
        }
        c.budget=t%2 ? cost : rand()%cost;
        compare(c,0);
        if (deferred) { deferred(); deferred=NULL; }
    }
    assert(jobs>0);
    mode=3;
    /* A changed candidate must not be skipped from stale worker results. */
    c.r[9]=600; c.budget=50000;
    memset(ram+BOUNDS,0,2400);
    for (int i=0;i<200;i++) store32(ram+BOUNDS+12*i,100);
    assert(bbv_sweep_prefix(&c,SP,0,600,&c.budget)==597);
    store32(ram+BOUNDS+1200,0);
    assert(!bbv_sweep_prefix(&c,SP,300,600,&c.budget));
    store32(ram+BOUNDS+1200,100);
    store32(ram+SP+288,100);
    assert(!bbv_sweep_prefix(&c,SP,300,600,&c.budget));
    /* Exact boundary and adjacent integer-root cases. */
    Sweep query={{(uint32_t)-65536,0,0},{0,0,0},0,90};
    uint8_t sphere[12]={0};
    store32(sphere,(uint16_t)-100); store32(sphere+8,10);
    assert(!reject_cost(&query,sphere));
    query.length=89;
    assert(reject_cost(&query,sphere)==116);
    sphere[2]=1;
    query.length=90;
    assert(reject_cost(&query,sphere)==116);
    query.length=91;
    assert(!reject_cost(&query,sphere));
    puts("PASS 12000 face setups, 5000 sweeps, pump limits, stale results and budgets");
}
