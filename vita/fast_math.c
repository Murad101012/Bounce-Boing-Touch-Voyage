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

#include "vertex_path.h"
/* Already transformed this vertex for the current draw. Reuse the clip
 * mask, preserving both aggregate masks and the original comparison. */
extern void __real_f_000D30FC(Context *);
static inline void bbv_project_vertex(Context *c) {
    if (UNLIKELY(c->r[15]!=0xd30fcu || c->thumb || c->budget<19))
        return __real_f_000D30FC(c);
    const uint8_t *sp=mem_read_span(c,c->r[13],12);
    if (UNLIKELY(!sp)) return __real_f_000D30FC(c);
    const uint8_t *v=mem_read_span(c,load32(sp),20);
    if (!v) return __real_f_000D30FC(c);
#ifdef BBV_MESH
    if (c->r[14]==0xa3794u) {
        const uint8_t *i=mem_read_span(c,c->r[13]+36,4);
        if (i && !load32(i)) bbv_mesh_begin(c);
    }
#endif
    if (load32(v+16)!=c->r[3]) {
        int ok = bbv_vertex_miss(c,sp);
#ifdef NGA_PROFILE
        extern unsigned bbv_vertex_counts[2];
        ++bbv_vertex_counts[!!ok];
#endif
        if (ok) return;
        return __real_f_000D30FC(c);
    }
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

void __wrap_f_000D30FC(Context *c) { bbv_project_vertex(c); }

#if defined(BBV_DIRECT_IMPORTS) && !defined(BBV_SCALAR_SCENE)
/* A3790..A37F0. The three projections use the same stack and mesh.
 * Preserve their order for duplicate indices and clipped triangles.
 * Each projection can still enter the original D30FC. The caller handles
 * an unexpected PC, an unwind or a budget stop at any continuation. */
void bbv_project_triangle(Context *c) {
    bbv_project_vertex(c);
    for (unsigned i=1;i<=2;i++) {
        uint32_t pc=0xa3794u+(i-1)*48u;
        if (UNLIKELY(c->exit || c->thumb || c->r[15]!=pc || c->budget<252)) return;
        uint32_t sp=c->r[13], base=c->r[4];
        uint8_t *stack=mem_write_span(c,sp,26);
        const uint8_t *id=mem_read_span(c,base+130,1);
        if (!id || !stack || stack!=mem_read_span(c,sp,26)) return;
        uint16_t index;
        memcpy(&index,stack+20+2*i,2);
        c->budget-=12;
        c->r[3]=index | ((uint32_t)*id<<16);
        c->r[2]=index;
        c->r[0]=base;
        c->r[1]=base+4;
        c->r[14]=pc+48;
        c->r[15]=0xd30fcu;
        store32(stack+4,sp+32);
        store32(stack+8,sp+28);
        store32(stack,c->r[6+i]);
        bbv_project_vertex(c);
    }
#ifdef NGA_PROFILE
    extern unsigned bbv_triangle_batches;
    ++bbv_triangle_batches;
#endif
}
#endif

#ifndef BBV_SCALAR_SCENE
/* Expand a row-major affine matrix. The lifted inner block charges 16
 * per element, so the complete guest cost is 2 + 3*(3 + 4*16). */
ENTRY(00078808,203)
    uint32_t dst=c->r[0], src=c->r[1], scratch=c->r[13]-8;
    const uint8_t *a=mem_read_span(c,src,48);
    uint8_t *d=mem_write_span(c,dst,64), *s=mem_write_span(c,scratch,8);
    if (!a || !d || !s || s!=mem_read_span(c,scratch,8) ||
        scratch-dst<64 || dst-scratch<8 || scratch-src<48 || src-scratch<8 ||
        (dst!=src && (dst-src<48 || src-dst<64))) return __real_f_00078808(c);
    memcpy(s,c->r+4,8);
    c->r[12]=load32(a+44);
    if (d!=a) memcpy(d,a,48);
    memset(d+48,0,12);
    store32(d+60,0x3f800000u);
    c->r[1]=0x3f800000u;
    c->r[2]=4;
    c->r[3]=dst+32;
    c->n=c->v=0; c->z=c->c=1;
    finish(c,c->r[14],203);
}
#endif

/* 781AC -> 780B8. Compute all three rows before storing (in-place input
 * is legal). Preserve both ARM stack frames and the caller-visible LR. */
ENTRY(000781AC,91)
    uint32_t sp=c->r[13], ret=c->r[14];
    const uint8_t *m=mem_read_span(c,c->r[1],48);
    const uint8_t *x=mem_read_span(c,c->r[2],12);
    uint8_t *d=mem_write_span(c,c->r[0],12);
    uint8_t *stack=mem_write_span(c,sp-56,56);
    if (!m || !x || !d || !stack || c->depth>RECOMP_DEPTH_LIMIT-3 ||
        c->r[0]-(sp-56)<56 || sp-56-c->r[0]<12 ||
        c->r[1]-(sp-56)<56 || sp-56-c->r[1]<48 ||
        c->r[2]-(sp-56)<56 || sp-56-c->r[2]<12)
        return __real_f_000781AC(c);
#ifdef NGA_PROFILE
    extern unsigned bbv_affine_calls;
    ++bbv_affine_calls;
#endif
    float a[12],v[3],out[3];
    memcpy(a,m,48); memcpy(v,x,12);
    for (unsigned i=0;i<3;i++) {
        const float *r=a+4*i;
        out[i]=((r[0]*v[0]+r[1]*v[1])+r[2]*v[2])+r[3];
    }
    uint32_t saved[]={c->r[0],c->r[5],c->r[6],c->r[7],c->r[8],c->r[9],c->r[10],0x781c8};
    memcpy(stack,saved,32);
    memcpy(stack+36,out,12);
    store32(stack+48,c->r[4]); store32(stack+52,ret);
    memcpy(d,out,12);
    c->r[0]=sp-20; memcpy(c->r+1,out,12);
    c->r[14]=0x781a4;
    finish(c,ret,91);
}

/* D2D28 / D2D84 compute a three-component difference / sum. Preserve
 * the guest's stack scratch, saved registers and final link register. */
static inline int bbv_vector3(Context *c, int add) {
    uint32_t sp=c->r[13]-40, ret=c->r[14];
    if (c->depth>=RECOMP_DEPTH_LIMIT || c->exit) return 0;
    for (int i=0;i<3;i++)
        if (sp-c->r[i]<12 || c->r[i]-sp<40) return 0;
    const uint8_t *a=mem_read_span(c,c->r[1],12), *b=mem_read_span(c,c->r[2],12);
    uint8_t *d=mem_write_span(c,c->r[0],12), *stack=mem_write_span(c,sp,40);
    if (!a || !b || !d || !stack || stack!=mem_read_span(c,sp,40)) return 0;
#ifdef NGA_PROFILE
    extern unsigned bbv_vector_calls;
    ++bbv_vector_calls;
#endif
    float x[3],y[3],z[3];
    memcpy(x,a,12); memcpy(y,b,12);
    for (int i=0;i<3;i++) z[i]=add ? x[i]+y[i] : x[i]-y[i];
    memcpy(stack+16,c->r+4,20); store32(stack+36,ret);
    memcpy(stack+4,z,12); memcpy(d,z,12);
    c->r[0]=sp+4; memcpy(c->r+1,z,12);
    c->r[14]=add?0xd2dc4u:0xd2d68u;
    finish(c,ret,26);
    return 1;
}
ENTRY(000D2D28,26)
    if (!bbv_vector3(c,0)) __real_f_000D2D28(c);
}
ENTRY(000D2D84,26)
    if (!bbv_vector3(c,1)) __real_f_000D2D84(c);
}

#ifdef BBV_DOT
/* Collision routines under 20098 repeatedly reduce 3D / 4D vectors.
 * The last branch is a tail call to CC4DC. r1 still holds the last
 * product, LR and NZCV survive, and the first PUSH remains in RAM. */
static inline int bbv_dot(Context *c,unsigned count) {
    uint32_t sp=c->r[13]-24, bytes=count*4;
    if (c->depth>=RECOMP_DEPTH_LIMIT || c->exit) return 0;
    for (int i=0;i<2;i++)
        if (sp-c->r[i]<bytes || c->r[i]-sp<24) return 0;
    const uint8_t *lhs=mem_read_span(c,c->r[0],bytes);
    const uint8_t *rhs=mem_read_span(c,c->r[1],bytes);
    uint8_t *stack=mem_write_span(c,sp,24);
    if (!lhs || !rhs || !stack || stack!=mem_read_span(c,sp,24)) return 0;
    float x[4],y[4];
    memcpy(x,lhs,bytes); memcpy(y,rhs,bytes);
    float sum=x[0]*y[0]+x[1]*y[1];
    if (count==4) sum+=x[2]*y[2];
    float last=x[count-1]*y[count-1];
    sum+=last;
    memcpy(stack,c->r+4,20); store32(stack+20,c->r[14]);
    memcpy(c->r,&sum,4); memcpy(c->r+1,&last,4);
    finish(c,c->r[14],count==3 ? 24 : 32);
#ifdef NGA_PROFILE
    extern unsigned bbv_dot_calls;
    ++bbv_dot_calls;
#endif
    return 1;
}
ENTRY(000D1A7C,24)
    if (!bbv_dot(c,3)) __real_f_000D1A7C(c);
}
ENTRY(000D1AC8,32)
    if (!bbv_dot(c,4)) __real_f_000D1AC8(c);
}
#endif
