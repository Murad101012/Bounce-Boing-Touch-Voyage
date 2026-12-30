/* Indirect N3D triangle -> three existing FluxGL shader inputs.
 * Each vertex record needs only one guest-page translation. Keep positions
 * in view space and UVs and smooth colours in shader units. Nothing is
 * submitted until the whole triangle passes the perspective checks. */
typedef struct {
    float ox, oy, oz, bias, y_scale, y_cut;
    int lit, rgb;
} BbvStream;

/* The GPU variant carries a signed offset in z and the unmodified w.
 * The projection shader adds them before clamping, including eye bias. */
static inline float bbv_depth_input(float z,float bias) {
#ifdef BBV_GPU_BIAS
    (void)z;
    return bias;
#else
    return z+bias;
#endif
}

static inline void bbv_unpack(GlesVert *v, uint32_t uv, uint32_t col, int mode) {
    v->u=(float)(int16_t)(uv>>16);
    v->v=(float)(int16_t)uv;
    if (mode) {
        v->g=(float)((col>>8)&255u);
        v->r=mode==2 ? (float)((col>>16)&255u) : v->g;
        v->b=mode==2 ? (float)(col&255u) : v->g;
        v->a=-1.0f;
    } else {
        v->r=v->g=v->b=1.0f;
        v->a=0.0f;
    }
}

#ifdef BBV_GEOMETRY_JOBS
/* Reuse the output slots. All pointers into the original mesh expire
 * when the next guest draw starts. Only these private values survive. */
static inline void bbv_finish_vertices(GlesVert *out,unsigned count) {
    for (unsigned i=0;i<count;i++) {
        GlesVert *v=out+i;
        uint32_t uv,col,mode;
        memcpy(&uv,&v->u,4); memcpy(&col,&v->v,4); memcpy(&mode,&v->a,4);
        bbv_unpack(v,uv,col,(int)mode);
    }
}
#endif

static inline int bbv_prepare_textured(Context *ctx, const uint32_t va[3],
        const BbvStream *s, GlesVert *out, float *max_y, int defer) {
    const uint8_t *vertices[3];
    float depth[3];
    for (unsigned k=0; k<3; ++k) {
        const uint8_t *p=mem_read_span(ctx, va[k], 32);
        if (UNLIKELY(!p)) return 0;
        float z=(float)(int32_t)load32(p+28)+s->oz;
        if (UNLIKELY(z<=1.0f)) return 0;
        vertices[k]=p;
        depth[k]=z;
    }
    int above=0;
    for (unsigned k=0; k<3; ++k) {
        const uint8_t *p=vertices[k];
        GlesVert *v=out+k;
        v->x=(float)(int32_t)load32(p+20)+s->ox;
        v->y=(float)(int32_t)load32(p+24)+s->oy;
        v->z=bbv_depth_input(depth[k],s->bias);
        v->w=depth[k];
        above |= v->y*s->y_scale >= s->y_cut*depth[k];
        uint32_t uv=load32(p+4);
        uint32_t col=s->lit?load32(p+12):0;
        uint32_t mode=s->lit ? (s->rgb?2u:1u) : 0u;
#ifdef BBV_GEOMETRY_JOBS
        if (defer) {
            memcpy(&v->u,&uv,4); memcpy(&v->v,&col,4); memcpy(&v->a,&mode,4);
            continue;
        }
#else
        (void)defer;
#endif
        bbv_unpack(v,uv,col,mode);
    }
    if (above) *max_y=1.0f;
    return 1;
}

static inline int bbv_emit_textured(Context *ctx, const uint32_t va[3],
        const BbvStream *s, GlesVert *out, float *max_y) {
    return bbv_prepare_textured(ctx,va,s,out,max_y,0);
}
