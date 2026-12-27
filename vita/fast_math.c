/* Targeted native paths for the Vita game image. Keep internal entry
 * points and partial-budget resumes in the generated implementation. */
#include "recomp.h"
static inline void finish(Context *c, uint32_t pc, int cost) {
    c->budget -= cost;
    c->thumb = pc & 1;
    c->r[15] = pc & (c->thumb ? ~1u : ~3u);
}
#define ENTRY(id,cost) \
    extern void __real_f_##id(Context *); \
    void __wrap_f_##id(Context *c) { \
        if (UNLIKELY(c->r[15] != 0x##id##u || c->thumb || c->budget < cost)) \
            return __real_f_##id(c);
#define FP(id,expr) ENTRY(id,1) \
    float x, y; memcpy(&x,c->r,4); memcpy(&y,c->r+1,4); \
    float z = (expr); memcpy(c->r,&z,4); finish(c,c->r[14],1); }
FP(000CC4DC, x+y)
FP(000CC4F4, x*y)
FP(000CC4EC, y != 0.0f ? x/y : 0.0f)
FP(000CC4FC, y-x)
FP(000CC50C, x-y)

/* Compose 3x4 affine transforms with the original addition order.
 * Both inputs may alias the destination. No FP contraction. */
ENTRY(0007795C,310)
    const uint8_t *lhs = mem_read_span(c,c->r[1],48);
    const uint8_t *rhs = mem_read_span(c,c->r[2],48);
    uint8_t *dst = mem_write_span(c,c->r[0],48);
    if (UNLIKELY(!lhs || !rhs || !dst)) return __real_f_0007795C(c);
    float a[12], b[12], out[12];
    memcpy(a,lhs,48); memcpy(b,rhs,48);
    for (int row=0;row<12;row+=4) {
        for (int j=0;j<4;j++)
            out[row+j]=(a[row]*b[j]+a[row+1]*b[j+4])+a[row+2]*b[j+8];
        out[row+3]+=a[row+3];
    }
    memcpy(dst,out,48);
    c->r[1]=c->r[0];
    memcpy(c->r,out+7,4);
    finish(c,c->r[14],310);
    c->r[14]=0x77D04;
}

/* Signed fixed-point rotation with per-product rounding. The CPU still
 * needs view coordinates for clipping and visibility before submission. */
ENTRY(000BE154,55)
    const uint8_t *m=mem_read_span(c,c->r[3],48);
    const uint8_t *sp=mem_read_span(c,c->r[13],4);
    if (UNLIKELY(!m || !sp)) return __real_f_000BE154(c);
    uint32_t addr=load32(sp);
    uint8_t *dest=mem_write_span(c,addr,12);
    if (UNLIKELY(!dest)) return __real_f_000BE154(c);
    uint64_t last=0;
    uint32_t v=0;
    for (int i=0;i<3;i++) {
        v=load32(m+16*i+12);
        for (int j=0;j<3;j++) {
            last=(uint64_t)((int64_t)(int32_t)c->r[j]*(int32_t)load32(m+16*i+4*j));
            v+=(uint32_t)((last+32768u)>>16);
        }
        store32(dest+i*4,v);
    }
    c->r[0]=v; c->r[1]=(uint32_t)((last+32768u)>>16);
    c->r[3]=(uint32_t)(last>>32); c->r[12]=addr;
    c->n=0; c->z=((uint32_t)last>>16)==0; c->c=(last>>15)&1;
    finish(c,c->r[14],55);
}

/* Already transformed this vertex for the current draw. Reuse the clip
 * mask, preserving both aggregate masks and the original comparison. */
ENTRY(000D30FC,19)
    const uint8_t *sp=mem_read_span(c,c->r[13],12);
    if (UNLIKELY(!sp)) return __real_f_000D30FC(c);
    const uint8_t *v=mem_read_span(c,load32(sp),20);
    if (!v || load32(v+16)!=c->r[3]) return __real_f_000D30FC(c);
    uint8_t *a=mem_write_span(c,load32(sp+4),1);
    uint8_t *b=mem_write_span(c,load32(sp+8),1);
    if (UNLIKELY(!a || !b)) return __real_f_000D30FC(c);
    uint8_t mask=v[11];
    *a &= mask;
    c->r[1]=*b;
    *b |= mask;
    c->r[0]=0;
    c->n=c->v=0; c->z=c->c=1;
    finish(c,c->r[14],19);
}
