#include "profile.h"
#ifdef NGA_PROFILE
#include "platform.h"
#include "ngage.h"
#include <vitaGL.h>
#ifdef __vita__
#include <psp2/power.h>
#endif
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/display.h>
#include <psp2/io/stat.h>

#define CAPACITY 600
#ifdef BBV_AFFINITY_TEST
#include "affinity_trial.h"
_Static_assert(CAPACITY==600,"Review the affinity schedule");
#endif
#define HOT_SIZE 4096u
#define SAMPLE_STRIDE 256u
static const char *phase_name[BBV_PHASES] = {
    "guest_other", "hle_slow", "geometry", "texture", "upload", "submit",
    "composite", "fbwalk", "worker_wait", "audio", "input",
    "asset", "fade", "pacing", "swap", "overlay",
    "arm_a6ac0", "arm_a36c0", "arm_29d5c", "arm_9a1fc", "in29_35f44", "in29_82b44", "in29_63e1c", "in29_671f4", "in29_20ea0", "in29_33f7c", "in29_87948", "in29_85044",
    "lr29_29f28", "lr29_29f3c", "lr29_29f70", "lr29_29f8c", "lr29_29fac", "lr29_29fc8", "lr29_2a0a0", "lr29_2a0e4", "lr29_2a110", "lr29_2a1e4", "lr29_2a20c"
};
typedef struct {
    uint32_t frame_us, telemetry_us, phase[BBV_PHASES], scene, gameplay, mode, heap;
    uint32_t tris, sprites, workers, width, height, upload_bytes, upload_calls;
    uint32_t asset_bytes, asset_calls, worker_us, audio_missing, vram_total, vram_free;
    uint32_t main_run_lo, main_run_valid, vblank, flux_valid;
    uint32_t delay_calls, delay_request, delay_elapsed;
    uint32_t tick, affinity, migrations, preempts, interrupts, releases;
    int core, prev_core, trial;
    unsigned collision_us,collision_n,collision_peak,sweep[5];
    unsigned draw_trial, draw_hits;
    unsigned math_trial, math_hits[4];
    unsigned gap_first,gap_last,gap_count,gap_before,gap_after;
    unsigned triangle_batches,material_pairs,state_hits;
    unsigned other_gap,other_from,other_to,sweep_trial;
    unsigned dots,mesh_sent,mesh_uses,ortho;
    unsigned batched,job_vertices,scene_max,scene_pc,vector_calls;
    uint32_t system_valid, active_mask, idle_lo[3], switches[3];
    unsigned vertices[2], zero_calls, pickup_hits, gpu_tris, lum_tris, affine_calls, vertex_reuses, fast_tris;
    int cpu_mhz, gpu_mhz, bus_mhz, xbar_mhz;
    VglFrameProfile flux;
    char level[48];
} BbvFrame;
typedef struct { uint32_t pc, count; } Hot;
static BbvFrame rows[CAPACITY], cur;
unsigned bbv_vertex_counts[2], bbv_zero_calls;
unsigned bbv_dot_calls,bbv_mesh_sent,bbv_mesh_uses,bbv_ortho_calls;
unsigned bbv_batched_calls,bbv_job_vertices,bbv_vector_calls;
unsigned bbv_sweep_stats[5],bbv_sweep_trial;
static uint32_t scene_tag,other_tag;
unsigned bbv_draw_trial, bbv_draw_hits;
unsigned bbv_math_trial, bbv_math_hits[4];
/* Tag gaps without extra clock reads. Boundary values are phase index + 1,
 * zero for a sample or frame boundary. These are observations, not PCs
 * sampled by interrupt inside a long-running direct guest function. */
static unsigned gap_first,gap_last,gap_count,gap_before;
unsigned bbv_triangle_batches,bbv_material_pairs,bbv_state_hits;
unsigned bbv_pickup_hits,bbv_gpu_tris,bbv_lum_tris,bbv_affine_calls,bbv_vertex_reuses,bbv_fast_tris;
static Hot hot[HOT_SIZE];
static uint32_t capture_tick, lost, samples, stride, count, epoch, phase;
static uint64_t last, frame_start, swap_tick;
static int status = BBV_CAPTURE_IDLE;
static unsigned saved_slot;
static int requested, paused;
static char level[48] = "unknown";
static atomic_uint audio_missing;
static unsigned audio_previous;
int bbv_prof_active;
static uint64_t now_us(void) { return sceKernelGetProcessTimeWide(); }
/* Delays are already part of their enclosing wall scope. Track the
 * explicit sleep requests separately, without double charging the phase. */
void bbv_prof_delay(uint32_t us) {
    if (!bbv_prof_active) { sceKernelDelayThread(us); return; }
    uint64_t before=now_us();
    sceKernelDelayThread(us);
    cur.delay_calls++;
    cur.delay_request+=us;
    cur.delay_elapsed+=(uint32_t)(now_us()-before);
}
/* 20098 is a subset of the existing 29F8C scope. Keep the parent
 * unchanged for comparisons with earlier profiles. */
uint64_t bbv_collision_start(void) {
    return bbv_prof_active && phase==BBV_LR_29F8C ? now_us()+1 : 0;
}
void bbv_collision_end(uint64_t started) {
    if (!started || !bbv_prof_active || phase!=BBV_LR_29F8C) return;
    unsigned dt=(unsigned)(now_us()+1-started);
    cur.collision_n++;
    cur.collision_us+=dt;
    if (dt>cur.collision_peak) cur.collision_peak=dt;
}
static void accrue(uint64_t now) {
    if (now >= last) {
        uint64_t dt = now - last;
        if (phase==BBV_OTHER && dt>cur.other_gap) {
            cur.other_gap=dt>UINT32_MAX ? UINT32_MAX : (unsigned)dt;
            cur.other_from=other_tag;
            cur.other_to=0;
            cur.gap_first=gap_first; cur.gap_last=gap_last;
            cur.gap_count=gap_count; cur.gap_before=gap_before; cur.gap_after=0;
        }
        other_tag=gap_first=gap_last=gap_count=gap_before=0;
        if (phase==BBV_29D5C && dt>cur.scene_max) {
            cur.scene_max=dt>UINT32_MAX ? UINT32_MAX : (unsigned)dt;
            cur.scene_pc=scene_tag;
        }
        if (dt > UINT32_MAX-cur.phase[phase]) cur.phase[phase] = UINT32_MAX;
        else cur.phase[phase] += (uint32_t)dt;
    }
    last = now;
}
void bbv_scene_mark(uint32_t pc) {
    if (phase!=BBV_29D5C) return;
    accrue(now_us());
    scene_tag=pc;
}
BbvScope bbv_prof_enter(unsigned next) {
    if (!bbv_prof_active) return (BbvScope){0,0};
    BbvScope s = {epoch,phase};
    unsigned peak=cur.other_gap;
    accrue(now_us());
    if (cur.other_gap>peak) cur.gap_after=next+1;
    if (next==BBV_29D5C) scene_tag=0;
    phase=next;
    return s;
}
void bbv_prof_leave(BbvScope *s) {
    if (!bbv_prof_active || !s->epoch || s->epoch != epoch) return;
    accrue(now_us());
    if (s->previous==BBV_OTHER) gap_before=phase+1;
    phase=s->previous;
}
void bbv_prof_request(void) { requested = 1; }
int bbv_prof_should_tick(void) { return bbv_prof_active || requested; }
int bbv_prof_status(unsigned *slot) { *slot = saved_slot; return status; }
void bbv_prof_pause(void) {
    if (!bbv_prof_active) return;
    paused=1;
#ifdef BBV_AFFINITY_TEST
    trial_restore();
    requested=1; /* end this trial before measuring another scene */
#endif
}
void bbv_prof_audio(unsigned missing) { atomic_fetch_add_explicit(&audio_missing, missing, memory_order_relaxed); }
void bbv_prof_workers(uint32_t us) { cur.worker_us += us; }
void bbv_prof_upload(uint32_t bytes) { cur.upload_calls++; cur.upload_bytes += bytes; }
void bbv_prof_asset(const char *leaf, uint32_t bytes) {
    if (strstr(leaf, "_level") && strstr(leaf, ".hgr"))
        snprintf(level, sizeof level, "%s", leaf);
    if (bbv_prof_active) { cur.asset_calls++; cur.asset_bytes += bytes; }
}
void bbv_prof_dispatch(uint32_t address) {
    if (phase==BBV_OTHER) {
        if (!gap_count++) gap_first=address;
        gap_last=address;
    }
    if (++stride < SAMPLE_STRIDE) return;
    stride = 0; samples++;
    uint32_t pc = address & ~1u;
    if (phase==BBV_OTHER) {
        unsigned peak=cur.other_gap;
        accrue(now_us());
        if (cur.other_gap>peak) cur.other_to=pc;
        other_tag=pc;
    }
    uint32_t i = ((pc >> 1) * 2654435761u) >> 20;
    for (unsigned probes=0; probes<16; probes++, i=(i+1)&(HOT_SIZE-1)) {
        Hot *h = &hot[i];
        if (!h->count || h->pc == pc) { h->pc=pc; h->count++; return; }
    }
    lost++;
}
static void reset_frame(void) {
    memset(&cur,0,sizeof cur);
    bbv_draw_hits=0;
    memset(bbv_math_hits,0,sizeof bbv_math_hits);
#if defined(BBV_MATH24) && !defined(BBV_AFFINITY_TEST) && !defined(BBV_COLLISION_JOBS)
    /* Keep 0.23 draw reuse on in both arms. */
    unsigned pos=capture_tick&3;
    bbv_math_trial=capture_tick<32 ? 0 : (pos==1 || pos==2 ? 2 : 1);
    cur.math_trial=bbv_math_trial;
#elif !defined(BBV_NO_DRAW_RUN) && !defined(BBV_AFFINITY_TEST) && !defined(BBV_COLLISION_JOBS)
    /* Warm up the first 32 ticks. Alternate the order of adjacent pairs
     * and keep the tick index when a pause removes a sample. */
    unsigned pos=capture_tick&3;
    bbv_draw_trial=capture_tick<32 ? 0 : (pos==1 || pos==2 ? 2 : 1);
    cur.draw_trial=bbv_draw_trial;
#endif
    memset(bbv_sweep_stats,0,sizeof bbv_sweep_stats);
#if defined(BBV_COLLISION_JOBS) && !defined(BBV_AFFINITY_TEST)
    /* ABBA on adjacent ticks. A skipped pause is visible in the CSV. */
    unsigned step=capture_tick&3;
    bbv_sweep_trial=(step==1 || step==2) ? 2 : 1;
    cur.sweep_trial=bbv_sweep_trial;
#endif
    other_tag=gap_first=gap_last=gap_count=gap_before=0;
    bbv_vertex_counts[0]=bbv_vertex_counts[1]=bbv_zero_calls=bbv_pickup_hits=0;
    bbv_triangle_batches=bbv_material_pairs=bbv_state_hits=0;
    bbv_gpu_tris=bbv_lum_tris=bbv_affine_calls=bbv_vertex_reuses=bbv_fast_tris=0;
    bbv_batched_calls=bbv_job_vertices=bbv_vector_calls=scene_tag=0;
    bbv_dot_calls=bbv_mesh_sent=bbv_mesh_uses=bbv_ortho_calls=0;
}
static void start(void) {
    memset(hot,0,sizeof hot);
    capture_tick=count=lost=samples=stride=0;
    reset_frame();
    if (++epoch == 0) ++epoch;
    phase=BBV_OTHER; paused=0;
    audio_previous=atomic_load(&audio_missing);
#ifdef BBV_AFFINITY_TEST
    trial_begin();
#endif
    last=frame_start=swap_tick=now_us();
    status = BBV_CAPTURE_RECORD;
    bbv_prof_active=1;
}
static void export_capture(void) {
    bbv_prof_active=0; /* No I/O takes place while collecting frames. */
    if (!count) { status = BBV_CAPTURE_EMPTY; return; }
    char path[128], tmp[144];
    unsigned slot;
    for (slot=1;slot<=9999;slot++) {
        SceIoStat st;
        snprintf(path,sizeof path,NGA_ROOT "/profile-%04u.csv",slot);
        if (sceIoGetstat(path,&st)<0) break;
    }
    if (slot>9999) { status = BBV_CAPTURE_LIMIT; return; }
    snprintf(tmp,sizeof tmp,"%s.tmp",path);
    FILE *f=fopen(tmp,"w");
    if (!f) { status = BBV_CAPTURE_ERROR; return; }
    fprintf(f,"# BBV profile 1, build=0.24-wave2, frames=%u, dispatch_stride=%u, dropped_samples=%u, total_samples=%u\n",count,SAMPLE_STRIDE,lost,samples);
    fprintf(f,"frame,level,scene,gameplay,fps_mode,frame_us,telemetry_us");
    for (unsigned p=0;p<BBV_PHASES;p++) fprintf(f,",%s_us",phase_name[p]);
    fprintf(f,",tris,sprites,workers,width,height,heap_bytes,upload_calls,upload_bytes,asset_calls,asset_bytes,worker_sum_us,audio_missing_samples,vram_total,vram_free,main_run_clocks_low,main_run_valid,vblank,flux_valid,flux_interval_us,draw_calls,indices,layout_hits,layout_misses,skipped_programs,skipped_textures,skipped_streams,shader_compiles,vertices_fast,vertices_fallback,zero_calls,cpu_mhz,gpu_mhz,bus_mhz,xbar_mhz,pickup_hits,gpu_tris,lum_tris,affine_calls,vertex_reuses,fast_tris");
    fprintf(f,",capture_tick,main_core,previous_core,affinity_mask,main_migrations,main_preempts,main_interrupts,main_releases,system_valid,active_cpu_mask");
    for (int c=0;c<3;c++) fprintf(f,",cpu%d_idle_low,cpu%d_switches",c,c);
    fprintf(f,",sleep_calls,sleep_request_us,sleep_elapsed_us,affinity_trial,batched_calls,job_vertices,scene_longest_us,scene_target,vector_calls,dot_calls,mesh_sent,mesh_uses,ortho_calls,collision_us,collision_calls,collision_peak_us,sweep_total,sweep_skipped,sweep_queued,sweep_worker,faces_native,other_gap_us,other_from,other_to,sweep_trial,triangle_batches,material_pairs,state_hits,draw_trial,draw_hits,math_trial,matrix3_calls,rows3_calls,rows4_calls,scene_gets,gap_first,gap_last,gap_count,gap_before,gap_after\n");
    for (unsigned i=0;i<count;i++) {
        const BbvFrame *r=&rows[i]; const VglFrameProfile *v=&r->flux;
        fprintf(f,"%u,%s,%08x,%u,%u,%u,%u",i+1,r->level,r->scene,r->gameplay,r->mode,r->frame_us,r->telemetry_us);
        for (unsigned p=0;p<BBV_PHASES;p++) fprintf(f,",%u",r->phase[p]);
        fprintf(f,",%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%d,%d,%d,%d,%u,%u,%u,%u,%u,%u",
          r->tris,r->sprites,r->workers,r->width,r->height,r->heap,r->upload_calls,r->upload_bytes,
          r->asset_calls,r->asset_bytes,r->worker_us,r->audio_missing,r->vram_total,r->vram_free,
          r->main_run_lo,r->main_run_valid,r->vblank,r->flux_valid,v->interval_us,v->draw_calls,v->indices,
          v->layout_hits,v->layout_misses,v->skipped_programs,v->skipped_textures,v->skipped_streams,v->shader_compiles,r->vertices[1],r->vertices[0],
          r->zero_calls,r->cpu_mhz,r->gpu_mhz,r->bus_mhz,r->xbar_mhz,
          r->pickup_hits,r->gpu_tris,r->lum_tris,r->affine_calls,r->vertex_reuses,r->fast_tris);
        fprintf(f,",%u,%d,%d,%u,%u,%u,%u,%u,%u,%u",r->tick,r->core,r->prev_core,
                r->affinity,r->migrations,r->preempts,r->interrupts,r->releases,
                r->system_valid,r->active_mask);
        for (int c=0;c<3;c++) fprintf(f,",%u,%u",r->idle_lo[c],r->switches[c]);
        fprintf(f,",%u,%u,%u,%d",r->delay_calls,r->delay_request,r->delay_elapsed,r->trial);
        fprintf(f,",%u,%u,%u,%u,%u,%u,%u,%u,%u",r->batched,r->job_vertices,r->scene_max,r->scene_pc,r->vector_calls,r->dots,r->mesh_sent,r->mesh_uses,r->ortho);
        fprintf(f,",%u,%u,%u",r->collision_us,r->collision_n,r->collision_peak);
        for (unsigned i=0;i<5;i++) fprintf(f,",%u",r->sweep[i]);
        fprintf(f,",%u,%u,%u,%u,%u,%u,%u,%u,%u",r->other_gap,r->other_from,r->other_to,r->sweep_trial,
                r->triangle_batches,r->material_pairs,r->state_hits,r->draw_trial,r->draw_hits);
        fprintf(f,",%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",r->math_trial,
                r->math_hits[0],r->math_hits[1],r->math_hits[2],r->math_hits[3],
                r->gap_first,r->gap_last,r->gap_count,r->gap_before,r->gap_after);
    }
    fprintf(f,"# dispatch samples (not function CPU time; direct calls are invisible)\npc,samples\n");
    for (unsigned i=0;i<HOT_SIZE;i++) if (hot[i].count) fprintf(f,"%08x,%u\n",hot[i].pc,hot[i].count);
    int failed=ferror(f); if (fclose(f)) failed=1;
    if (!failed && !vita_replace_file(tmp,path)) { saved_slot = slot; status = BBV_CAPTURE_SAVED; }
    else status = BBV_CAPTURE_ERROR;
}
void bbv_prof_frame(uint32_t scene,int gameplay,unsigned mode,uint32_t heap,
                   uint32_t tris,uint32_t sprites,unsigned workers,unsigned width,unsigned height) {
    if (bbv_prof_active) {
        uint64_t t=now_us(); accrue(t);
        cur.tick=++capture_tick; /* A gap marks a skipped pause or suspend. */
        if (!paused && t-swap_tick<=UINT32_MAX) {
            cur.frame_us=(uint32_t)(t-swap_tick);
            cur.telemetry_us=(uint32_t)(frame_start-swap_tick);
            cur.scene=scene; cur.gameplay=gameplay; cur.mode=mode; cur.heap=heap;
            cur.tris=tris; cur.sprites=sprites; cur.workers=workers;
            cur.width=width; cur.height=height;
            cur.vram_total=vglMemTotal(VGL_MEM_VRAM); cur.vram_free=vglMemFree(VGL_MEM_VRAM);
            SceKernelThreadInfo info={0}; info.size=sizeof info;
            if (sceKernelGetThreadInfo(sceKernelGetThreadId(),&info)==0) {
                cur.main_run_lo=(uint32_t)info.runClocks; cur.main_run_valid=1;
                cur.core=info.currentCpuId; cur.prev_core=info.lastExecutedCpuId;
                cur.affinity=info.currentCpuAffinityMask;
                cur.migrations=info.changeCpuCount;
                cur.preempts=info.threadPreemptCount;
                cur.interrupts=info.intrPreemptCount;
                cur.releases=info.threadReleaseCount;
            }
            SceKernelSystemInfo system_info={0};
            system_info.size=sizeof system_info;
            if (sceKernelGetSystemInfo(&system_info)==0) {
                cur.system_valid=1;
                cur.active_mask=system_info.activeCpuMask;
                for (int c=0;c<3;c++) {
                    cur.idle_lo[c]=(uint32_t)system_info.cpuInfo[c].idleClock;
                    cur.switches[c]=system_info.cpuInfo[c].threadSwitchCount;
                }
            }
            cur.vblank=(uint32_t)sceDisplayGetVcount();
            cur.flux_valid=vglGetFrameProfile(&cur.flux);
            unsigned a=atomic_load(&audio_missing); cur.audio_missing=a-audio_previous; audio_previous=a;
            snprintf(cur.level,sizeof cur.level,"%s",level);
            memcpy(cur.vertices,bbv_vertex_counts,sizeof cur.vertices);
            cur.zero_calls=bbv_zero_calls;
            cur.pickup_hits=bbv_pickup_hits; cur.gpu_tris=bbv_gpu_tris;
            cur.lum_tris=bbv_lum_tris; cur.affine_calls=bbv_affine_calls;
            cur.draw_hits=bbv_draw_hits;
            memcpy(cur.math_hits,bbv_math_hits,sizeof cur.math_hits);
            cur.triangle_batches=bbv_triangle_batches;
            cur.material_pairs=bbv_material_pairs; cur.state_hits=bbv_state_hits;
            cur.vertex_reuses=bbv_vertex_reuses; cur.fast_tris=bbv_fast_tris;
#ifdef __vita__
            /* Read only. Zero between samples, negative means API error. */
            if (count%60==0) {
                cur.cpu_mhz=scePowerGetArmClockFrequency();
                cur.gpu_mhz=scePowerGetGpuClockFrequency();
                cur.bus_mhz=scePowerGetBusClockFrequency();
                cur.xbar_mhz=scePowerGetGpuXbarClockFrequency();
            }
#endif
#ifdef BBV_AFFINITY_TEST
            cur.trial=trial_failed ? -1 : (trial_pinned ? 2 : 1);
#endif
            cur.batched=bbv_batched_calls;
            cur.job_vertices=bbv_job_vertices;
            cur.vector_calls=bbv_vector_calls;
            cur.dots=bbv_dot_calls; cur.ortho=bbv_ortho_calls;
            cur.mesh_sent=bbv_mesh_sent; cur.mesh_uses=bbv_mesh_uses;
            memcpy(cur.sweep,bbv_sweep_stats,sizeof cur.sweep);
            rows[count++]=cur;
        }
        if (count==CAPACITY || requested) {
            requested=0;
#ifdef BBV_AFFINITY_TEST
            if (!trial_restore()) trial_restore();
#endif
            bbv_math_trial=bbv_draw_trial=0;
            bbv_sweep_trial=0;
            export_capture();
#ifdef BBV_AFFINITY_TEST
            if (trial_pinned) status = BBV_CAPTURE_RESTART;
#endif
            return;
        }
#ifdef BBV_AFFINITY_TEST
        trial_next(count);
#endif
        reset_frame(); paused=0;
        audio_previous=atomic_load(&audio_missing);
        swap_tick=t; last=frame_start=now_us();
    } else if (requested) { requested=0; start(); }
}
#endif

#if defined(__vita__) && defined(NGA_PROFILE)
/* Linker probes cover calls crossing object boundaries and entry-table
 * dispatches. Intra-object direct branches stay in the enclosing timer.
 * The existing exclusive clock handles nested calls and early returns. */
struct Context;
#define ARM_PROBE(id,phase) \
    extern void __real_f_##id(struct Context *); \
    void __wrap_f_##id(struct Context *c) { \
        BBV_SCOPE(phase); \
        __real_f_##id(c); \
    }
ARM_PROBE(000A6AC0,BBV_A6AC0)
ARM_PROBE(000A36C0,BBV_A36C0)
ARM_PROBE(00029D5C,BBV_29D5C)
ARM_PROBE(0009A1FC,BBV_9A1FC)
#undef ARM_PROBE
/* Measure only direct children while their parent timer is current. */
#define CHILD_PROBE(id,key) \
    extern void __real_f_##id(struct Context *); \
    void __wrap_f_##id(struct Context *c) { \
        if (bbv_prof_active && phase==BBV_29D5C) { \
            BBV_SCOPE(key); \
            __real_f_##id(c); \
        } else __real_f_##id(c); \
    }
CHILD_PROBE(00035F44,BBV_35F44)
CHILD_PROBE(00082B44,BBV_82B44)
CHILD_PROBE(00063E1C,BBV_63E1C)
CHILD_PROBE(000671F4,BBV_671F4)
CHILD_PROBE(00020EA0,BBV_20EA0)
CHILD_PROBE(00033F7C,BBV_33F7C)
CHILD_PROBE(00087948,BBV_87948)
CHILD_PROBE(00085044,BBV_85044)
#undef CHILD_PROBE
#endif
