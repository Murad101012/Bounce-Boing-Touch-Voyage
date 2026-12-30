/* Speculative A36C0 projections. Only the render thread reads guest pages
 * or commits results. The worker publishes immutable prefixes in order.
 * A busy worker never stalls D30FC waiting for an individual vertex. */
#include <stdatomic.h>
extern void bbv_mesh_retire(void);
extern int bbv_mesh_submit(void (*task)(void));

enum { BBV_MESH_LIMIT=256 };
static struct {
    uint8_t m[164], src[10*BBV_MESH_LIMIT];
    unsigned count;
    BbvProjection result[BBV_MESH_LIMIT];
    uint8_t valid[BBV_MESH_LIMIT];
    atomic_uint ready;
} bbv_mesh;
static unsigned bbv_mesh_live; /* only read/written by the render thread */

static void bbv_mesh_run(void) {
    for (unsigned i=0;i<bbv_mesh.count;i++) {
        bbv_mesh.valid[i]=bbv_project(bbv_mesh.m,bbv_mesh.src+i*10,bbv_mesh.result+i);
        if ((i&15)==15 || i+1==bbv_mesh.count)
            atomic_store_explicit(&bbv_mesh.ready,i+1,memory_order_release);
    }
}

/* Copy only directly mapped pages. Even valid meshes can straddle 4K. */
static int bbv_mesh_copy(Context *c,uint8_t *to,uint32_t addr,unsigned size) {
    if (addr>UINT32_MAX-size) return 0;
    while (size) {
        unsigned n=4096-(addr&4095);
        if (n>size) n=size;
        const uint8_t *p=mem_read_span(c,addr,n);
        if (!p) return 0;
        memcpy(to,p,n);
        addr+=n; to+=n; size-=n;
    }
    return 1;
}

static void bbv_mesh_begin(Context *c) {
    bbv_mesh_live=0;
    uint32_t base=c->r[0];
    const uint8_t *p=mem_read_span(c,base,168);
    if (!p || base+4!=c->r[1] || p[135]!=10 || !p[140] || p[141]!=8 ||
        p[142]!=2 || p[143] || !(p[128]&64) || (p[129]&2)) return;
    uint32_t range=load32(p+124);
    unsigned n=range>>16;
    if ((range&65535) || n<64 || n>512) return;
    uint32_t addr=load32(p+24);
    if (addr>UINT32_MAX-8*n) return;
    /* Find the largest referenced index without following guest pointers
     * on a worker. Avoid allocating a remap table for sparse models. */
    unsigned max=0;
    while (n) {
        unsigned run=(4096-(addr&4095))/8;
        if (run>n) run=n;
        if (!run) return;
        const uint8_t *idx=mem_read_span(c,addr,run*8);
        if (!idx) return;
        for (unsigned i=0;i<run;i++,idx+=8) {
            uint16_t ids[3]; memcpy(ids,idx,6);
            for (unsigned k=0;k<3;k++) if (ids[k]>max) max=ids[k];
        }
        n-=run; addr+=run*8;
    }
    if (max>=BBV_MESH_LIMIT || max<47) return;
    bbv_mesh_retire();
    if (!bbv_mesh_copy(c,bbv_mesh.src,load32(p+16),10*(max+1))) return;
    memcpy(bbv_mesh.m,p+4,164);
    bbv_mesh.count=max+1;
    atomic_store_explicit(&bbv_mesh.ready,0,memory_order_relaxed);
    if (bbv_mesh_submit(bbv_mesh_run)) {
        bbv_mesh_live=base+4;
#ifdef NGA_PROFILE
        extern unsigned bbv_mesh_sent;
        bbv_mesh_sent+=max+1;
#endif
    }
}

/* GCC lowers these unaligned, fixed-size copies to NEON loads on Vita.
 * The first two blocks overlap by four bytes to cover exactly 32..59. */
typedef uint8_t BbvBytes16 __attribute__((vector_size(16)));
static inline BbvBytes16 bbv_mesh_diff(const uint8_t *a,const uint8_t *b) {
    BbvBytes16 x,y;
    memcpy(&x,a,sizeof x); memcpy(&y,b,sizeof y);
    return x^y;
}
static inline int bbv_mesh_matches(const uint8_t *m,const uint8_t *b) {
    BbvBytes16 d=bbv_mesh_diff(m+32,b+32) | bbv_mesh_diff(m+44,b+44);
    d|=bbv_mesh_diff(m+72,b+72) | bbv_mesh_diff(m+88,b+88);
    d|=bbv_mesh_diff(m+104,b+104) | bbv_mesh_diff(m+148,b+148);
    uint64_t halves[2];
    memcpy(halves,&d,sizeof d);
    return !(halves[0]|halves[1]);
}

static inline int bbv_mesh_take(Context *c,const uint8_t *m,const uint8_t *s,
                                BbvProjection *out) {
    unsigned i=c->r[2];
    if (!bbv_mesh_live || c->r[1]!=bbv_mesh_live ||
        i>=atomic_load_explicit(&bbv_mesh.ready,memory_order_acquire) ||
        !bbv_mesh.valid[i]) return 0;
    /* A draw may reuse the same descriptor for another camera or model.
     * Check all arithmetic inputs, not just the address or vertex tag. */
    const uint8_t *saved=bbv_mesh.m;
    const uint8_t *xyz=bbv_mesh.src+10*i;
    if (!m[136] || !(m[124]&64) || m[130]!=saved[130] ||
        load32(s)!=load32(xyz) || load32(s+2)!=load32(xyz+2) ||
        !bbv_mesh_matches(m,saved)) return 0;
    *out=bbv_mesh.result[i];
#ifdef NGA_PROFILE
    extern unsigned bbv_mesh_uses;
    ++bbv_mesh_uses;
#endif
    return 1;
}
