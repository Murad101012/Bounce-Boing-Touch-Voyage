/* Two persistent workers plus the render thread. Never call GL, allocate
 * guest pages or run guest code on a worker. The producer stays inside
 * the pixel pass or draw submission until all writes have completed. */
#include <psp2/kernel/threadmgr.h>
#include <stdatomic.h>
typedef struct {
    SceUID thread, start, done;
    atomic_uint posted, finished;
    uint32_t addr, count, result;
#ifdef NGA_PROFILE
    uint32_t elapsed_us;
#endif
#ifdef BBV_GEOMETRY_JOBS
    GlesVert *vertices;
#endif
#ifdef BBV_MESH
    void (*project)(void);
#endif
    uint32_t *dst;
} BbvJob;
static BbvJob bbv_jobs[2];
static unsigned bbv_workers;
static int bbv_attempted;
#ifdef BBV_MESH
void bbv_mesh_retire(void);
#else
#define bbv_mesh_retire() ((void)0)
#endif

/* Published by the render thread before posting jobs. The three slices
 * do not overlap and GL submission happens only after their completion.
 * Each slice reports 1 for visible pixels and 256 for a changed texture. */
#include "overlay_span.h"
static uint32_t *bbv_overlay_target;
static uint16_t *bbv_overlay_previous;
static int bbv_overlay_valid;
static uint32_t *bbv_bg_target;
static uint16_t *bbv_bg_previous;
static uint16_t bbv_bg_clear;
static int bbv_bg_was_empty;

static uint32_t bbv_span(uint32_t addr, uint32_t n, uint32_t *dst) {
    uint32_t dark = 0;
    while (n) {
        uint32_t off = addr & (PAGE_SIZE-1u);
        uint32_t chunk = (PAGE_SIZE-off)/2u;
        if (chunk > n) chunk = n;
        const uint16_t *src = (const uint16_t *)(read_pages[addr >> PAGE_SHIFT]+off);
        if (bbv_overlay_target && dst) {
            uint16_t *prev=bbv_overlay_previous+(dst-bbv_overlay_target);
            dark |= bbv_overlay_span(src,prev,dst,chunk,bbv_overlay_valid);
            dst+=chunk;
        } else if (bbv_bg_target && dst) {
            uint16_t *out=(uint16_t *)(write_pages[addr >> PAGE_SHIFT]+off);
            uint16_t *prev=bbv_bg_previous+(dst-bbv_bg_target);
            uint32_t k=0;
            if (bbv_bg_was_empty)
                k=bbv_clear_span(out,chunk,bbv_bg_clear) ? chunk : gles_skip_empty(src,chunk);
            for (;k<chunk;++k) {
                uint16_t px=src[k];
                if (px!=GLES_SENTINEL) out[k]=GLES_SENTINEL;
                if (px==bbv_bg_clear || px==GLES_SENTINEL) {
                    if (dst[k]) { dst[k]=0; dark|=256; }
                    prev[k]=GLES_SENTINEL;
                } else {
                    dark|=1;
                    if (prev[k]!=px || !dst[k]) {
                        prev[k]=px;
                        dst[k]=gles_rgb565_to_rgba8888(px,255);
                        dark|=256;
                    }
                }
            }
            dst+=chunk;
        } else if (dst) {
            dark += gles_decode_2d(dst, src, chunk);
            dst += chunk;
        } else if (gles_skip_empty(src, chunk) != chunk) {
            return 1;
        }
        n -= chunk;
        addr += chunk*2;
    }
    return dark;
}

static int bbv_worker(SceSize size, void *arg) {
    (void)size;
    unsigned index;
    memcpy(&index,arg,sizeof(index));
    BbvJob *j = bbv_jobs+index;
    for (;;) {
        if (sceKernelWaitSema(j->start,1,NULL)<0) continue;
        unsigned ticket=atomic_load_explicit(&j->posted,memory_order_acquire);
        if (!ticket) break;
        #ifdef NGA_PROFILE
        uint32_t start_us=sceKernelGetProcessTimeLow();
#endif
#ifdef BBV_MESH
        if (j->project) j->project();
        else
#endif
#ifdef BBV_GEOMETRY_JOBS
        if (j->vertices) bbv_finish_vertices(j->vertices,j->count);
        else
#endif
            j->result=bbv_span(j->addr,j->count,j->dst);
#ifdef NGA_PROFILE
        j->elapsed_us=sceKernelGetProcessTimeLow()-start_us;
#endif
        atomic_store_explicit(&j->finished,ticket,memory_order_release);
        sceKernelSignalSema(j->done,1);
    }
    return 0;
}

static void bbv_stop_jobs(void) {
    bbv_mesh_retire();
    while (bbv_workers) {
        BbvJob *j=&bbv_jobs[--bbv_workers];
        atomic_store(&j->posted,0);
        sceKernelSignalSema(j->start,1);
        sceKernelWaitThreadEnd(j->thread,NULL,NULL);
        sceKernelDeleteThread(j->thread);
        sceKernelDeleteSema(j->start);
        sceKernelDeleteSema(j->done);
    }
}

static void bbv_init_jobs(void) {
    bbv_attempted=1;
    if (atexit(bbv_stop_jobs)) return;
    for (unsigned i=0; i<2; ++i) {
        BbvJob *j=&bbv_jobs[i];
        j->start=sceKernelCreateSema("bbv_start",0,0,1,NULL);
        if (j->start<0) break;
        j->done=sceKernelCreateSema("bbv_done",0,0,1,NULL);
        if (j->done<0) { sceKernelDeleteSema(j->start); break; }
        j->thread=sceKernelCreateThread(i?"bbv_pixels2":"bbv_pixels1",bbv_worker,
            0x60,32768,0,i?SCE_KERNEL_CPU_MASK_USER_2:SCE_KERNEL_CPU_MASK_USER_1,NULL);
        if (j->thread<0 || sceKernelStartThread(j->thread,sizeof(i),&i)<0) {
            if (j->thread>=0) sceKernelDeleteThread(j->thread);
            sceKernelDeleteSema(j->done);
            sceKernelDeleteSema(j->start);
            break;
        }
        ++bbv_workers;
    }
    nga_logf("GPU3 frame workers=%u + main",bbv_workers);
}

static int bbv_post(BbvJob *j) {
    unsigned ticket=atomic_load(&j->posted)+1;
    atomic_store_explicit(&j->posted,ticket?ticket:1,memory_order_release);
    return sceKernelSignalSema(j->start,1)>=0;
}

static void bbv_join(BbvJob *j) {
    unsigned ticket=atomic_load(&j->posted);
    BBV_SCOPE(BBV_WORKER_WAIT);
    do {
        if (sceKernelWaitSema(j->done,1,NULL)<0) sceKernelDelayThread(10);
    } while (atomic_load_explicit(&j->finished,memory_order_acquire)!=ticket);
    BBV_WORKER_US(j->elapsed_us);
}

#ifdef BBV_MESH
/* Drain the single outstanding snapshot before another producer can
 * reuse this ticket, including shutdown and a failed semaphore post. */
static BbvJob *bbv_mesh_pending;
void bbv_mesh_retire(void) {
    if (!bbv_mesh_pending) return;
    bbv_join(bbv_mesh_pending);
    bbv_mesh_pending->project=NULL;
    bbv_mesh_pending=NULL;
}
#ifdef BBV_COLLISION_JOBS
/* A collision scan may borrow the last worker only if its previous
 * snapshot is finished. Do not wait for an unfinished projection. */
int bbv_mesh_available(void) {
    if (!bbv_workers) return 0;
    BbvJob *j=bbv_mesh_pending;
    if (j && atomic_load_explicit(&j->finished,memory_order_acquire)!=
             atomic_load_explicit(&j->posted,memory_order_relaxed)) return 0;
    bbv_mesh_retire();
    return 1;
}
#endif
int bbv_mesh_submit(void (*task)(void)) {
    if (!bbv_workers || bbv_mesh_pending) return 0;
    BbvJob *j=&bbv_jobs[bbv_workers-1];
    j->project=task;
    if (!bbv_post(j)) { j->project=NULL; return 0; }
    bbv_mesh_pending=j;
    return 1;
}
#endif

#ifdef BBV_GEOMETRY_JOBS
#include "geometry_jobs.h"
#endif

/* dst=NULL checks for a completely empty 3D background. Nonempty
 * backgrounds still take the original compositing path. */
static int bbv_parallel(uint32_t addr,uint32_t n,uint32_t *dst,uint32_t *result) {
    BBV_SCOPE(BBV_FBWALK);
    if (n<65536u || (addr&1) || n>(UINT32_MAX-addr)/2) return 0;
    if (!bbv_attempted) bbv_init_jobs();
    if (!bbv_workers) return 0;
    for (uint32_t p=addr>>PAGE_SHIFT; p<=((addr+2*n-1)>>PAGE_SHIFT); ++p)
        if (!read_pages[p] || ((!dst || bbv_bg_target) && read_pages[p]!=write_pages[p])) return 0;
    bbv_mesh_retire();
    uint32_t chunk=(n/(bbv_workers+1))&~31u;
    uint32_t total=0;
    unsigned sent=0;
    for (unsigned i=0; i<bbv_workers; ++i) {
        BbvJob *j=bbv_jobs+i;
        j->addr=addr+2*chunk*i;
        j->count=chunk;
        j->dst=dst?dst+chunk*i:NULL;
        if (bbv_post(j)) sent|=1u<<i;
        else total+=bbv_span(j->addr,chunk,j->dst);
    }
    uint32_t begin=chunk*bbv_workers;
    total+=bbv_span(addr+2*begin,n-begin,dst?dst+begin:NULL);
    for (unsigned i=0; i<bbv_workers; ++i) if (sent&(1u<<i)) {
        BbvJob *j=bbv_jobs+i;
        bbv_join(j);
        total+=j->result;
    }
    *result=total;
    return 1;
}
