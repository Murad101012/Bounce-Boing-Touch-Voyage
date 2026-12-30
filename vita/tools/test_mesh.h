/* Compiled alongside the real semaphore workers in test_wave18.c. */
static inline void finish(Context *c,uint32_t pc,int cost) { abort(); }
#include "vertex_path.h"
#ifdef BBV_COLLISION_JOBS
#include "collision.c"

static void test_sweep_worker(Context *c) {
    Sweep s={{0,0,0},{0,0,0},1,0};
    bbv_workers=0;
    start_tail(c,&s,1024,256);
    assert(!bbv_mesh_pending && !live_array);
    bbv_workers=2;
    fail_mask=2;
    start_tail(c,&s,1024,256);
    assert(!bbv_mesh_pending && !live_array);
    fail_mask=0;
    for (unsigned round=0;round<256;round++) {
        s.center[0]=round;
        start_tail(c,&s,1024,256);
        assert(live_array==1024 && bbv_mesh_pending==bbv_jobs+1);
        memset(ram+1024,round,3072);
        bbv_mesh_retire();
        assert(atomic_load(&batch.ready));
        for (unsigned k=0;k<batch.count;k++)
            assert(batch.cost[k]==reject_cost(&s,batch.spheres+12*k));
    }
    puts("PASS 256 worker snapshots, unavailable worker and failed semaphore post");
}
#endif

static void test_mesh(Context *c) {
#ifdef BBV_COLLISION_JOBS
    test_sweep_worker(c);
#endif
    uint8_t *base=ram+256, *m=base+4, *idx=ram+1024, *src=ram+4000;
    memset(ram,0,sizeof ram);
    c->r[0]=256; c->r[1]=260;
    store32(base+124,96u<<16);
    base[135]=10; base[140]=1; base[141]=8; base[142]=2; base[128]=64;
    store32(base+16,4000); store32(base+24,1024);
    for (unsigned i=0;i<96;i++) {
        for (unsigned j=0;j<3;j++) {
            uint16_t id=(i+j)%96;
            memcpy(idx+8*i+2*j,&id,2);
        }
        for (unsigned j=0;j<6;j++) src[10*i+j]=(uint8_t)rand();
    }
    store32(m+72,65536); store32(m+92,65536); store32(m+116,90000);
    store32(m+56,500); store32(m+152,100000);
    GlesVert vertices[210]={0};
    for (unsigned round=0;round<600;round++) {
        bbv_workers=1+round%2;
        fail_mask=round%11==0 ? 3 : 0;
        store32(m+116,90000+round);
        bbv_mesh_begin(c);
        assert(!!bbv_mesh_live==!fail_mask);
        /* Guest inputs can be modified immediately after launch. */
        m[72]^=1; src[0]^=1;
        unsigned sent=bbv_start_vertices(vertices,210);
        bbv_join_vertices(sent);
        assert(!bbv_mesh_pending);
        if (fail_mask) continue;
        BbvProjection a,b;
        c->r[2]=0;
        assert(!bbv_mesh_take(c,m,src,&a));
        src[0]^=1;
        assert(!bbv_mesh_take(c,m,src,&a));
        m[72]^=1;
        for (unsigned i=0;i<96;i++) {
            c->r[2]=i;
            assert(bbv_mesh_take(c,m,src+10*i,&a));
            assert(bbv_project(m,src+10*i,&b));
            assert(!memcmp(&a,&b,sizeof a));
        }
        c->r[2]=96;
        assert(!bbv_mesh_take(c,m,src,&a));
        c->r[2]=0;
        for (unsigned i=0;i<164;i++) {
            if ((i>=32 && i<60) || (i>=72 && i<120) || i==130 ||
                i>=148) {
                m[i]^=1;
                assert(!bbv_mesh_take(c,m,src,&a));
                m[i]^=1;
            }
        }
        for (unsigned i=0;i<6;i++) {
            src[i]^=1;
            assert(!bbv_mesh_take(c,m,src,&a));
            src[i]^=1;
        }
    }
    fail_mask=0;
    store32(base+16,8100); bbv_mesh_begin(c); assert(!bbv_mesh_live);
    store32(base+16,4000);
    idx[1]=1; bbv_mesh_begin(c); assert(!bbv_mesh_live);
    idx[1]=0;
    store32(base+124,63u<<16); bbv_mesh_begin(c); assert(!bbv_mesh_live);
    puts("PASS 600 projection batches, input changes, page boundaries and worker reuse");
}
