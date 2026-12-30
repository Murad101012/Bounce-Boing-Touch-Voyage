/* Native helpers for the verified 20098 loop in Vita's code003 copy.
 * The guest still owns contact resolution and scene mutation. */
#include "recomp.h"
#ifdef BBV_COLLISION
#ifdef NGA_PROFILE
extern unsigned bbv_sweep_stats[5];
#define COUNT(i,n) (bbv_sweep_stats[i]+=(n))
#else
#define COUNT(i,n) ((void)0)
#endif

typedef struct {
    uint32_t direction[3],center[3],radius,length;
} Sweep;

static inline int32_t signed16(const uint8_t *p) {
    int16_t h;
    memcpy(&h,p,2);
    return h;
}

/* ARM MUL/MLA wrap before the arithmetic shifts. A rejected triangle
 * costs 40+3, plus 65+8 if the guest also calls 1FF08 (integer sqrt).
 * A zero result always leaves this candidate for the original loop. */
static inline unsigned reject_cost(const Sweep *s,const uint8_t *sphere) {
    uint32_t x=s->center[0]-signed16(sphere);
    uint32_t y=s->center[1]-signed16(sphere+2);
    uint32_t z=s->center[2]-signed16(sphere+4);
    uint32_t r=load32(sphere+8)+s->radius;
    uint32_t outside=x*x+y*y+z*z-r*r;
    if ((int32_t)outside<=0) return 0;
    uint32_t dot=(uint32_t)((int32_t)(x*s->direction[0])>>16)
                +(uint32_t)((int32_t)(y*s->direction[1])>>16)
                +(uint32_t)((int32_t)(z*s->direction[2])>>16);
    uint32_t disc=dot*dot-outside;
    if ((int32_t)dot>0 || (int32_t)disc<0) return 43;
    /* -dot - floor(sqrt(disc)) > length, with a positive bound. */
    if ((int32_t)s->length<0 || 0u-dot<=s->length) return 0;
    uint32_t bound=0u-dot-s->length;
    return (uint64_t)bound*bound>disc ? 116 : 0;
}

#ifdef BBV_COLLISION_JOBS
#include <stdatomic.h>
extern int bbv_mesh_available(void);
extern int bbv_mesh_submit(void (*task)(void));
/* A worker scans the second half of a long list. Snapshot only immutable
 * inputs, publish once, then leave all guest reads and commits to main. */
enum { SWEEP_CAP=256 };
static struct {
    Sweep query;
    uint8_t spheres[SWEEP_CAP*12],cost[SWEEP_CAP];
    uint16_t run[SWEEP_CAP];
    unsigned count;
    atomic_uint ready;
} batch;
static uint32_t live_array;
static unsigned split;

static void classify_tail(void) {
    unsigned run=0;
    for (unsigned i=batch.count;i--;) {
        batch.cost[i]=reject_cost(&batch.query,batch.spheres+12*i);
        run=batch.cost[i] ? run+1 : 0;
        batch.run[i]=(uint16_t)run;
    }
    atomic_store_explicit(&batch.ready,1,memory_order_release);
}

static void start_tail(Context *c,const Sweep *s,uint32_t addr,unsigned total) {
    live_array=0;
#ifdef NGA_PROFILE
    extern unsigned bbv_sweep_trial;
    if (bbv_sweep_trial==1) return;
#endif
    if (total<96 || total>SWEEP_CAP*2 || !addr || !bbv_mesh_available()) return;
    split=total/2;
    unsigned n=total-split;
    uint32_t p=addr+split*12;
    unsigned bytes=n*12;
    unsigned first=4096-(p&4095);
    if (first>bytes) first=bytes;
    const uint8_t *src=mem_read_span(c,p,first);
    if (!src) return;
    memcpy(batch.spheres,src,first);
    if (first<bytes) {
        src=mem_read_span(c,p+first,bytes-first);
        if (!src) return;
        memcpy(batch.spheres+first,src,bytes-first);
    }
    batch.query=*s;
    batch.count=n;
    atomic_store_explicit(&batch.ready,0,memory_order_relaxed);
    if (bbv_mesh_submit(classify_tail)) {
        live_array=addr;
        COUNT(2,n);
    }
}
#endif

unsigned bbv_sweep_prefix(Context *c,uint32_t sp,uint32_t start,uint32_t end,
                          int32_t *budget) {
    if (*budget<232 || start>=end || end>INT32_MAX || start%3 || end%3 ||
        c->thumb || c->exit || c->depth>=RECOMP_DEPTH_LIMIT) return 0;
    const uint8_t *p=mem_read_span(c,sp+172,120);
    const uint8_t *magic=mem_read_span(c,0x20c30,4);
    if (!p || !magic || load32(magic)!=0x55555556u) return 0;
    uint32_t addr=load32(p);
    unsigned i=start/3, total=end/3;
    if (total>(UINT32_MAX-addr)/12 || (addr&3)) return 0;
    Sweep s={{load32(p+20),load32(p+16),load32(p+12)},
             {load32(p+48),load32(p+44),load32(p+40)},load32(p+116),load32(p+36)};
    if (!start) {
        COUNT(0,total);
#ifdef BBV_COLLISION_JOBS
        start_tail(c,&s,addr,total);
#endif
    }
    /* Leave the final iteration intact. It overwrites all temporary
     * registers and NZCV before use, then takes the original exit. */
    unsigned first=i, workers=0;
    unsigned last_call=0,workers_before=0;
    int32_t before_call=0;
    while (i+1<total && *budget>=232) {
        uint32_t cursor=addr+12*i;
        unsigned n=(4096-(cursor&4095))/12;
        if (n>total-i-1) n=total-i-1;
        if (!n) break;
        const uint8_t *src=mem_read_span(c,cursor,12*n);
        if (!src) break;
        const uint8_t *costs=NULL;
#ifdef BBV_COLLISION_JOBS
        if (live_array && live_array==addr && total==split+batch.count) {
            if (i<split) {
                if (n>split-i) n=split-i;
            } else if (atomic_load_explicit(&batch.ready,memory_order_acquire) &&
                       !memcmp(&batch.query,&s,sizeof s)) {
                /* Validate only the rejected prefix. Rechecking the whole
                 * remaining list at every contact can be quadratic. */
                unsigned k=i-split;
                if (!batch.run[k]) break;
                if (n>batch.run[k]) n=batch.run[k];
                if (!memcmp(batch.spheres+k*12,src,n*12)) costs=batch.cost+k;
            }
        }
#endif
        unsigned k=0;
        for (;k<n && *budget>=232;k++) {
            unsigned cost=costs ? costs[k] : reject_cost(&s,src+k*12);
            if (!cost) break;
            if (cost==116) {
                last_call=i+k;
                before_call=*budget;
                workers_before=workers;
            }
            workers+=costs!=NULL;
            *budget-=(int32_t)cost;
        }
        i+=k;
        if (k<n) break;
    }
    /* A later budget exit can spill only the dirty registers and
     * leave r0..r3/LR/NZCV from the last 1FF08 call in Context. Replay
     * this call through generated code even if its candidate missed. */
    if (before_call) {
        i=last_call;
        *budget=before_call;
        workers=workers_before;
    }
    COUNT(3,workers);
    COUNT(1,i-first);
    return 3*(i-first);
}

#ifdef BBV_DIRECT_IMPORTS
extern int bbv_reserve_i2f(Context *c);
static inline uint32_t bits32(float f) {
    uint32_t u;
    memcpy(&u,&f,4);
    return u;
}

/* Fuse nine signed-short conversions, two D2D28 calls and the cross
 * product. All pointers are checked before reserving import pump ticks. */
int bbv_face_setup(Context *c) {
    uint32_t sp=c->r[13],lo=sp-40;
    uint8_t *stack=mem_write_span(c,lo,200);
    const uint8_t *slot=mem_read_span(c,sp+176,4);
    if (!stack || stack!=mem_read_span(c,lo,200) || !slot) return 0;
    uint32_t face=load32(slot)+2*c->r[5];
    const uint8_t *idx=mem_read_span(c,face,6);
    if (!idx || face-lo<200 || lo-face<6) return 0;
    uint16_t ids[3];
    memcpy(ids,idx,6);
    uint32_t addr=0;
    float v[3][3],a[3],b[3];
    for (unsigned i=0;i<3;i++) {
        addr=c->r[6]+6u*ids[i];
        const uint8_t *pt=mem_read_span(c,addr,6);
        if (!pt || addr-lo<200 || lo-addr<6) return 0;
        for (unsigned j=0;j<3;j++) v[i][j]=(float)signed16(pt+2*j);
    }
    if (!bbv_reserve_i2f(c)) return 0;
    for (unsigned j=0;j<3;j++) {
        a[j]=v[1][j]-v[0][j];
        b[j]=v[2][j]-v[0][j];
    }
    uint8_t *frame=stack+40;
    memcpy(frame+100,v[0],12); memcpy(frame+88,v[1],12); memcpy(frame+76,v[2],12);
    store32(frame+28,bits32(v[0][0])); store32(frame+32,bits32(v[1][0]));
    memcpy(frame+148,a,12); memcpy(frame+136,b,12);
    memcpy(stack+4,b,12); memcpy(stack+16,c->r+4,16);
    store32(stack+32,addr); store32(stack+36,0x205e0);
    c->r[10]=bits32(a[1]*b[2]-a[2]*b[1]);
    c->r[11]=bits32(a[2]*b[0]-a[0]*b[2]);
    float last=a[1]*b[0];
    c->r[0]=bits32(a[0]*b[1]-last);
    c->r[8]=c->r[1]=bits32(last);
    c->r[2]=bits32(b[1]); c->r[3]=bits32(b[2]);
    c->r[14]=c->r[15]=0x20654;
    COUNT(4,1);
    return 1;
}
#endif
#endif
