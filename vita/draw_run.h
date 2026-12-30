/* Reuse setup only for adjacent single triangles of the same active
 * textured batch. No guest pointer or vertex data is retained. */
#pragma once
typedef struct {
    uint32_t nr, frame, tick, n3d, scale;
    int vertices;
    uint8_t bias;
    uint8_t filter;
    float camera[5];
    uint8_t state[72];  /* NRenderer +04..+4B, excludes the triangle counter */
    BbvStream stream;
} BbvDrawRun;
static BbvDrawRun bbv_run;

#ifdef NGA_PROFILE
extern unsigned bbv_draw_trial, bbv_draw_hits;
#endif
static inline int bbv_draw_enabled(void) {
#ifdef NGA_PROFILE
    return bbv_draw_trial!=1;
#else
    return 1;
#endif
}

static inline void bbv_note_draw(Context *ctx, uint32_t nr, const BbvStream *stream) {
    if (gles_n3d_obj<0x20000000u || gles_n3d_obj>=0x30000000u ||
        gles_tex_cache[bbv_tex_slot].gl_tex!=gles_state.tex ||
        gles_tex_cache_frame[bbv_tex_slot]!=gles_tex_hash_frame) return;
    const uint8_t *state=mem_read_span(ctx,nr+4,72);
    const uint8_t *obj=mem_read_span(ctx,gles_n3d_obj+0x80,7);
    if (!state || !obj || !(obj[0]&64) || !load32(state) || !load32(state+4)) return;
    bbv_run.frame=gles_tex_hash_frame;
    bbv_run.tick=gles_tex_tick;
    bbv_run.vertices=gles_vert_count;
    bbv_run.n3d=gles_n3d_obj;
    bbv_run.scale=gles_active_vp_scale;
    bbv_run.bias=obj[6];
    bbv_run.filter=!!gles_tex_linear;
    float camera[]={gles_vp_cx,gles_vp_cy,gles_vp_focal,gles_near_p,gles_far_p};
    memcpy(bbv_run.camera,camera,sizeof camera);
    memcpy(bbv_run.state,state,sizeof bbv_run.state);
    bbv_run.stream=*stream;
    bbv_run.nr=nr;
}

static inline int bbv_repeat_draw(Context *ctx,uint32_t nr,uint32_t tris) {
    if (bbv_run.nr!=nr || bbv_run.frame!=gles_tex_hash_frame ||
        bbv_run.tick!=gles_tex_tick || !gles_state.valid ||
        bbv_run.vertices!=gles_vert_count || gles_vert_count+3>GLES_MAX_VERTS ||
        !bbv_gpu || !gles_persp_fix || bbv_run.n3d!=gles_n3d_obj ||
        bbv_run.scale!=gles_active_vp_scale || bbv_run.filter!=!!gles_tex_linear) return 0;
    const uint8_t *state=mem_read_span(ctx,nr+4,72);
    const uint8_t *obj=mem_read_span(ctx,gles_n3d_obj+0x80,7);
    const uint8_t *indices=mem_read_span(ctx,tris,12);
    if (!state || !obj || !indices || !(obj[0]&64) || obj[6]!=bbv_run.bias ||
        memcmp(state,bbv_run.state,sizeof bbv_run.state)) return 0;
    GlesTexEntry *tex=&gles_tex_cache[bbv_tex_slot];
    if (!tex->gl_tex || tex->gl_tex!=gles_state.tex ||
        gles_tex_cache_frame[bbv_tex_slot]!=gles_tex_hash_frame ||
        tex->gl_tex==gles_eye_tex || tex->gl_tex==gles_wm_sign_bt_tex ||
        tex->gl_tex==gles_wm_sign_bbv_tex) return 0;
    float camera[]={gles_vp_cx,gles_vp_cy,gles_vp_focal,gles_near_p,gles_far_p};
    if (memcmp(camera,bbv_run.camera,sizeof camera)) return 0;
    uint32_t va[]={load32(indices),load32(indices+4),load32(indices+8)};
    if (!va[0] || !va[1] || !va[2]) return 0;
    /* Object-space correction can change without a camera or batch change. */
    BbvStream s=bbv_run.stream;
    s.ox=gles_cam_err_valid ? gles_obj_err[0] : 0;
    s.oy=gles_cam_err_valid ? gles_obj_err[1] : 0;
    s.oz=gles_cam_err_valid ? gles_obj_err[2] : 0;
    int defer=0;
#ifdef BBV_GEOMETRY_JOBS
    defer=bbv_workers && gles_vert_count>=36;
#endif
    if (!bbv_prepare_textured(ctx,va,&s,gles_verts+gles_vert_count,&gles_frame_max_y,defer)) return 0;
    /* Match the normal last-slot hit, including LRU order and exactly one
     * texture timing interval in either arm of the profiling trial. */
    {
        BBV_SCOPE(BBV_TEXTURE);
        tex->last_use=bbv_run.tick=++gles_tex_tick;
    }
#ifdef BBV_GEOMETRY_JOBS
    if (defer) bbv_pending+=3;
#endif
    bbv_run.vertices=(gles_vert_count+=3);
    ++gles_frame_tris;
#ifdef NGA_PROFILE
    extern unsigned bbv_gpu_tris,bbv_fast_tris;
    ++bbv_draw_hits;
    ++bbv_gpu_tris;
    ++bbv_fast_tris;
#endif
    return 1;
}
