#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "recomp.h"
#include "gpu_stream_types.inc"
#include "gpu_stream.h"
#include "vertex_reuse.h"

static uint8_t ram[8192];
static uint8_t *pages[]={ram,ram+4096};
static uint32_t guest_read32(unsigned addr) { return load32(ram+addr); }
static float bbv_channel(unsigned n) { return (float)n/255.f; }

static int reference(Context *ctx, const uint32_t *va, const BbvStream *s,
                     GlesVert *gles_verts, float *y) {
    const int gles_persp_fix=1,indirect=1,live_persp=1,gles_cam_err_valid=1;
    const int gpu_view=1,has_lit=s->lit,smooth=1,rgb_lit=s->rgb,has_tex=1;
    const int gl_tex=1,gles_eye_tex=2,tex_env=0;
    const float flat_r=0,flat_g=0,flat_b=0,gles_vp_focal=600,live_z_shift=s->bias;
    float gles_obj_err[]={s->ox,s->oy,s->oz},bbv_view[]={0,s->y_scale,0,s->y_cut};
    int gles_vert_count=0,gles_frame_tris=0;
#define gles_frame_max_y (*y)
#include "renderer.inc"
#undef gles_frame_max_y
}

static unsigned fallback;
#undef CALL
#undef RETURNED
#define CALL(fn) (++fallback)
#define RETURNED(pc) ((void)0)
static void call(Context *ctx) {
    uint32_t reg0_=42,reg1_=43,reg2_=7,reg3_=123,reg4_=345,reg5_=5,reg6_=6,reg7_=7;
    uint32_t reg8_=8,reg9_=9,reg10_=10,reg11_=11,reg12_=12,reg13_=32,reg14_,reg15_;
    uint8_t flag_n_=1,flag_z_=0,flag_c_=0,flag_v_=1;
    int budget_=ctx->budget;
#include "call.inc"
}

int main(void) {
    Context c={0};
    c.read_pages=c.write_pages=pages;
    uint32_t va[]={256,512,768};
    for (int i=0;i<20000;++i) {
        for (int j=0;j<3;++j) {
            uint8_t *v=ram+va[j];
            store32(v+4, (uint32_t)rand() << 1 | (rand()&1u));
            store32(v+12, rand());
            store32(v+20,rand()%500000-250000);
            store32(v+24,rand()%500000-250000);
            store32(v+28,2+rand()%500000);
        }
        float view3=(float)(rand()%10000-5000)*.001f;
        BbvStream s={-.125f,.25f,-.5f,(float)(i%100-50),1.25f,view3,i&1,(i>>1)&1};
        GlesVert ref[3],out[3];
        float a=-2,b=-2;
        assert(reference(&c,va,&s,ref,&a));
        s.y_cut=-.72f-view3;
        assert(bbv_emit_textured(&c,va,&s,out,&b));
        assert(a==b && !memcmp(ref,out,sizeof ref));
        GlesVert prev[3];
        memcpy(prev,out,sizeof prev);
        uint32_t addr=va[i%3];
        va[i%3]=4096-8;
        assert(!bbv_emit_textured(&c,va,&s,out,&b));
        va[i%3]=addr;
        store32(ram+addr+28,1);
        assert(!bbv_emit_textured(&c,va,&s,out,&b));
        assert(b==a && !memcmp(prev,out,sizeof out));
    }
    store32(ram+32,256); store32(ram+36,64); store32(ram+40,65);
    store32(ram+256+16,123);
    for (unsigned m=0;m<256;++m) {
        ram[267]=m; ram[64]=0xa5; ram[65]=0x5a;
        c.r[4]=c.r[13]=0;
        c.budget=19;
        call(&c);
        assert(!fallback && c.budget==0 && c.r[0]==0 && c.r[1]==0x5a);
        assert(c.r[4]==345 && c.r[13]==32 && c.r[15]==0xa3794 && c.r[14]==c.r[15]);
        assert(c.z && c.c && !c.n && !c.v);
        assert(ram[64]==(0xa5&m) && ram[65]==(0x5a|m));
    }
    c.budget=18; call(&c);
    c.budget=100; c.thumb=1; call(&c);
    c.thumb=0; c.depth=RECOMP_DEPTH_LIMIT; call(&c);
    c.depth=0; store32(ram+256+16,100); call(&c);
    store32(ram+32,4090); call(&c);
    assert(fallback==5 && c.budget==100);
    puts("PASS 20000 shader input triples, page and near-plane fallbacks, 256 masks, spill and budget checks");
}
