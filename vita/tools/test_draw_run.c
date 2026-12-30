/* Host test for pre-GL streams, including deferred colour/UV expansion. */
#include "recomp.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#define __vita__ 1
#define NGA_PROFILE 1
#define BBV_GPU_BIAS 1
#define BBV_GEOMETRY_JOBS 1
#define PAGE_SIZE 4096u
#define BBV_SCOPE(x) ((void)0)
#define glBindTexture(...) ((void)0)
#define glTexParameteri(...) ((void)0)
typedef uint32_t GLuint;
unsigned bbv_draw_trial,bbv_draw_hits,bbv_gpu_tris,bbv_fast_tris,bbv_pending;
static int bbv_gpu=1,bbv_workers=1,gles_tex_linear=1,gles_cam_err_valid=1;
static int gles_n3d_persp=1,gles_frame_tris,fallback,flushes;
static uint32_t gles_n3d_obj=0x20000000u,gles_eye_tex,gles_wm_sign_bt_tex,gles_wm_sign_bbv_tex;
static float gles_obj_err[3],bbv_view[8],gles_frame_max_y;
static float gles_vp_cx=212,gles_vp_cy=120,gles_vp_focal=250;
static uint8_t ram[4096*4],*pages[1<<20];
static Context c;
static uint32_t guest_read32(uint32_t a) { return mem_read32(&c,a); }
static void guest_write32(uint32_t a,uint32_t b) { mem_write32(&c,a,b); }
static uint8_t host_read8(Context *ctx,uint32_t a) { return mem_read8(ctx,a); }
static void gles_begin_3d_if_needed(Context *ctx,uint32_t fb,uint32_t w,uint32_t h) {}
static void gles_flush_batch(void);
#include "submit.inc"
static void gles_flush_batch(void) {
    ++flushes;
    bbv_pending=gles_vert_count=0;
}
typedef struct { uint32_t frame, header[18], vertices[3][8]; } Record;
typedef struct {
    GlesVert v[3];
    float view[8],max_y;
    GlesBatchState state;
    uint32_t triangles,tick,last,queued,flushed,guest,slow,used;
} Result;
enum { N=25000 };
static Record records[N];
static Result reference[N];
static void synthetic(void) {
    for (unsigned i=0;i<N;i++) {
        Record *p=&records[i];
        p->frame=1+i/256;
        p->header[0]=424; p->header[1]=240;
        p->header[6]=0x20600000u+((i/53)%9)*1024;
        p->header[9]=0x707;
        p->header[10]=0x811|(i&256?0x13000:0);
        for (int j=0;j<3;j++) {
            for (int k=0;k<7;k++) p->vertices[j][k]=rand();
            p->vertices[j][7]=2+rand()%4000;
        }
    }
}
static void reset(unsigned mode) {
    bbv_draw_trial=mode; bbv_draw_hits=bbv_fast_tris=bbv_gpu_tris=0;
    bbv_pending=gles_frame_tris=gles_vert_count=fallback=flushes=0;
    gles_tex_tick=bbv_tex_slot=0;
    gles_frame_max_y=-2;
    memset(&gles_state,0,sizeof gles_state);
    memset(&bbv_run,0,sizeof bbv_run);
    memset(gles_tex_cache,0,sizeof gles_tex_cache);
    memset(gles_tex_cache_frame,0,sizeof gles_tex_cache_frame);
    memset(bbv_view,0,sizeof bbv_view);
    memset(ram,0,sizeof ram);
}
static void run(unsigned mode,int vary,int check) {
    reset(mode);
    unsigned frame=0;
    for (int i=0;i<N;i++) {
        const Record *p=records+i;
        if (p->frame!=frame) {
            frame=gles_tex_hash_frame=p->frame;
            gles_flush_batch(); gles_state.valid=0;
        }
        int t=vary?i%151:0;
        c.r[0]=t==10?4096-32:128;
        c.r[1]=t==13?8192-4:512;
        c.r[2]=1;
        memcpy(ram+c.r[0]+4,p->header,72);
        for (unsigned j=0;j<3;j++) {
            unsigned a=1024+32*j;
            if(t==12 && !j) a=12288-16;
            store32(ram+c.r[1]+4*j,a);
            memcpy(ram+a,p->vertices[j],32);
            if (t==11) store32(ram+a+28,1);
        }
        ram[0x80]=t==2?0:64;
        ram[0x86]=t==4?129:127;
        gles_vp_focal=t==5?180:250;
        gles_vp_cx=t==6?215:212;
        gles_near_p=t==7?31:32;
        gles_far_p=t==8?29000:26384;
        gles_active_vp_scale=t==9?2:1;
        gles_obj_err[0]=t==3?3.75f:0;
        gles_obj_err[2]=t==14?-0.75f:0;
        gles_cam_err_valid=t!=15;
        gles_tex_linear=t!=16;
        gles_eye_tex=t==17?p->header[6]:0;
        gles_persp_fix=t!=18;
        if (t==19) gles_state.valid=0;
        if (t==20) ++gles_tex_hash_frame;
        if (t==21) gles_flush_batch();
        if (t==22) store32(ram+c.r[0]+48,9);
        int before=gles_frame_tris;
        gles_submit_nr_tris(&c,0,424,240);
        if (!check) continue;
        Result r={0};
        if (gles_frame_tris>before) memcpy(r.v,gles_verts+gles_vert_count-3,sizeof r.v);
        r.queued=bbv_pending; r.flushed=flushes; r.guest=guest_read32(c.r[0]+100);
        r.slow=fallback; r.used=gles_vert_count; r.state=gles_state; r.max_y=gles_frame_max_y;
        r.triangles=gles_frame_tris; r.tick=gles_tex_tick; r.last=gles_tex_cache[bbv_tex_slot].last_use;
        memcpy(r.view,bbv_view,sizeof r.view);
        if(mode==1) reference[i]=r;
        else if(memcmp(reference+i,&r,sizeof r)) {
            fprintf(stderr,"Mismatch at triangle %d, case %d\n",i,t);
            exit(1);
        }
    }
}
int main(int argc,char **argv) {
    for (int i=0;i<4;i++) pages[i]=ram+4096*i;
    pages[gles_n3d_obj>>12]=ram;
    c.read_pages=c.write_pages=pages;
    if (argc>1) {
        FILE *f=fopen(argv[1],"rb"); assert(f && fread(records,sizeof(Record),N,f)==N);
        fclose(f);
    } else synthetic();
    for (int vary=0;vary<=1;vary++) {
        run(1,vary,1); assert(!bbv_draw_hits);
        run(2,vary,1);
        printf("PASS %d submissions, vary=%d, matches=%u, fallback=%d\n",N,vary,bbv_draw_hits,fallback);
        assert(bbv_draw_hits>N/2);
    }
    if (argc>2) for (int k=0;k<208;k++) {
        int mode=(k%4==0 || k%4==3)?1:2;
        clock_t a=clock();
        for (int j=0;j<8;j++) run(mode,0,0);
        printf("TIME %d %.3f\n",mode,(clock()-a)*1e6/CLOCKS_PER_SEC);
    }
}
