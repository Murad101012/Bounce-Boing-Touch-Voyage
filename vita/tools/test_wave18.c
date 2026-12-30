/* Host-side test of the real ticket logic with POSIX semaphores. */
#include <assert.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include "recomp.h"
#include "gpu_stream_types.inc"
#include "gpu_stream.h"
#include "zero_batch.h"

typedef unsigned SceSize;
typedef int SceUID;
static sem_t sems[4];
static unsigned fail_mask;
static int sceKernelSignalSema(int id,int delta) {
    assert(delta==1);
    if (id<2 && (fail_mask&(1u<<id))) return -1;
    return sem_post(&sems[id]);
}
static int sceKernelWaitSema(int id,int delta,void *timeout) {
    assert(delta==1 && !timeout);
    return sem_wait(&sems[id]);
}
#define sceKernelDelayThread(us) ((void)0)
#define BBV_SCOPE(x) ((void)0)
#define BBV_WORKER_US(x) ((void)0)
static unsigned pixel_runs[2];
static unsigned bbv_span(uint32_t addr,uint32_t n,uint32_t *dst) {
    (void)n; (void)dst;
    return ++pixel_runs[addr];
}
#include "jobs.inc"
static void *worker(void *arg) {
    bbv_worker(sizeof(unsigned),arg);
    return NULL;
}
static uint8_t ram[8192];
static uint8_t *pages[]={ram,ram+4096,NULL};

#ifdef BBV_MESH
#include "test_mesh.h"
#endif

static void test_scene(Context *c) {
    store32(ram+180,512);
    for (unsigned i=0;i<120;i++) {
        store32(ram+512+4*i,1024+4*i);
        store32(ram+1024+4*i,2048+64*i%4096);
        store32(ram+2048+64*i%4096+40,0xd2914);
    }
    assert(bbv_zero_prefix(c,0,2,117,10000,65535)==114);
    assert(bbv_zero_prefix(c,0,3,117,10000,6)==6);
    assert(!bbv_zero_prefix(c,0,3,117,10000,0));
    assert(!bbv_zero_prefix(c,0,3,117,50,65535));
    store32(ram+1024+4*20,8192);
    assert(bbv_zero_prefix(c,0,3,117,10000,65535)==17);
    store32(ram+2048+64*11+40,0xd2915);
    assert(bbv_zero_prefix(c,0,3,117,10000,65535)==8);
    c->exit=1;
    assert(!bbv_zero_prefix(c,0,3,117,10000,65535));
    c->exit=0;
    store32(ram+180,4090);
    assert(!bbv_zero_prefix(c,0,0,117,10000,65535));
}
int main(void) {
    Context c={.read_pages=pages,.write_pages=pages};
    test_scene(&c);
    pthread_t workers[2];
    unsigned ids[]={0,1};
    for (int i=0;i<4;i++) assert(!sem_init(&sems[i],0,0));
    for (unsigned i=0;i<2;i++) {
        bbv_jobs[i].start=i; bbv_jobs[i].done=i+2;
        atomic_store(&bbv_jobs[i].posted,UINT32_MAX-1);
        assert(!pthread_create(&workers[i],NULL,worker,&ids[i]));
    }
#ifdef BBV_MESH
    test_mesh(&c);
#endif
    GlesVert scalar[405], parallel[405];
    uint32_t va[]={256,512,768};
    float y1=-2,y2=-2;
    for (unsigned it=0; it<1500; it++) {
        unsigned n=3*(it%135);
        bbv_workers=(it/135)%3;
        fail_mask=(it%11==0)?(it%4):0;
        for (unsigned j=0;j<n;j+=3) {
            BbvStream s={.125f,-.25f,.5f,(float)(int)(it%32)-16.f,1.25f,-.72f,j&1,(j>>1)&1};
            for (unsigned k=0;k<3;k++) {
                uint8_t *v=ram+va[k];
                store32(v+4,((uint32_t)rand()<<1)|1);
                store32(v+12,rand());
                store32(v+20,rand()); store32(v+24,rand());
                store32(v+28,2+rand()%500000);
            }
            assert(bbv_emit_textured(&c,va,&s,scalar+j,&y1));
            assert(bbv_prepare_textured(&c,va,&s,parallel+j,&y2,1));
            float z=(float)(int32_t)load32(ram+va[0]+28)+s.oz;
            assert(parallel[j].w+parallel[j].z==z+s.bias);
        }
        memset(ram,0xaa,1024);
        unsigned sent=bbv_start_vertices(parallel,n);
        bbv_join_vertices(sent);
        assert(!memcmp(scalar,parallel,n*sizeof(GlesVert)) && y1==y2);
        fail_mask=0;
        for (unsigned i=0;i<2;i++) {
            BbvJob *job=bbv_jobs+i;
            assert(!job->vertices);
            job->addr=i;
            assert(bbv_post(job));
            bbv_join(job);
            assert(job->result==it+1);
        }
    }
    for (unsigned i=0;i<2;i++) {
        atomic_store(&bbv_jobs[i].posted,0);
        sem_post(&sems[i]);
        pthread_join(workers[i],NULL);
    }
    puts("PASS scene guards, 1500 mixed geometry/pixel batches, ticket wrap, post failure and depth input");
}
