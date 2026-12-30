#ifndef BBV_MATH24_H
#define BBV_MATH24_H
#include "recomp.h"

#ifdef NGA_PROFILE
extern unsigned bbv_math_trial, bbv_math_hits[4];
#define BBV_USE_MATH (bbv_math_trial!=1)
#define BBV_MATH_HIT(i) (++bbv_math_hits[i])
#else
#define BBV_USE_MATH 1
#define BBV_MATH_HIT(i) ((void)0)
#endif

/* A complete call or nothing. Leave partial budgets, remapped pages,
 * overlapping stack scratch and non-entry resumes to generated code. */
static inline int bbv_full_call(Context *c,uint32_t pc,int cost) {
    return BBV_USE_MATH && c->r[15]==pc && !c->thumb && !c->exit &&
        c->budget>=cost && c->depth<RECOMP_DEPTH_LIMIT;
}
static inline int bbv_intersects(const void *a,unsigned n,const void *b,unsigned m) {
    return (uintptr_t)a-(uintptr_t)b<m || (uintptr_t)b-(uintptr_t)a<n;
}
static inline void bbv_math_return(Context *c,unsigned slot,int cost,uint32_t lr) {
    BBV_MATH_HIT(slot);
    (void)slot;
    c->budget-=cost;
    c->thumb=lr&1;
    c->r[15]=lr&(c->thumb ? ~1u : ~3u);
}
static inline int bbv_matrix3(Context *c) {
    /* 7 entry instructions, three 58-instruction rows with 15 calls each.
     * The lift charges the entire last block even on a taken branch. */
    if (!bbv_full_call(c,0x716c4,226)) return 0;
    uint32_t sp=c->r[13]-88,lr=c->r[14];
    uint8_t *s=mem_write_span(c,sp,88), *out=mem_write_span(c,c->r[0],36);
    const uint8_t *a=mem_read_span(c,c->r[1],36),*b=mem_read_span(c,c->r[2],36);
    if (!s || !out || !a || !b || mem_read_span(c,sp,88)!=s ||
        bbv_intersects(s,88,a,36) || bbv_intersects(s,88,b,36) ||
        bbv_intersects(s,88,out,36)) return 0;
    float x[9],y[9],v[9],tail[3];
    memcpy(x,a,36); memcpy(y,b,36);
    for (int i=0;i<9;i+=3) for (int j=0;j<3;j++) {
        tail[j]=x[i+2]*y[j+6];
        v[i+j]=(x[i]*y[j]+x[i+1]*y[j+3])+tail[j];
    }
    memcpy(s+52,c->r+4,32); store32(s+84,lr);
    for (int j=0;j<3;j++) memcpy(s+48-4*j,tail+j,4);
    memcpy(s+4,v,36); memcpy(out,v,36);
    memcpy(c->r,v,16); memcpy(c->r+12,v+7,4); memcpy(c->r+14,v+8,4);
    c->n=c->v=0; c->z=c->c=1;
    bbv_math_return(c,0,226,lr);
    return 1;
}

/* Each output is stored before the next input row is read. Preserve
 * in-place projections and the temporary value left in saved r3. */
static inline int bbv_rows(Context *c,int four) {
    int cost=four ? 205 : 70;
    if (!bbv_full_call(c,four ? 0x7b644 : 0x7820c,cost)) return 0;
    unsigned size=four ? 40 : 32, len=four ? 64 : 44, width=four ? 16 : 12;
    uint32_t sp=c->r[13]-size,lr=c->r[14];
    uint8_t *s=mem_write_span(c,sp,size), *out=mem_write_span(c,c->r[2],four ? 64 : 12);
    const uint8_t *a=mem_read_span(c,c->r[0]+(four ? 108u : 0u),len);
    const uint8_t *b=mem_read_span(c,c->r[1],width);
    if (!s || !out || !a || !b || mem_read_span(c,sp,size)!=s ||
        bbv_intersects(s,size,a,len) || bbv_intersects(s,size,b,width) ||
        bbv_intersects(s,size,out,four ? 64 : 12) ||
        (four && (bbv_intersects(out,64,a,len) || bbv_intersects(out,64,b,width)))) return 0;
    memcpy(s,c->r+(four ? 3 : 4),size-4); store32(s+size-4,lr);
    float last=0,sum=0;
    for (int i=0;i<(four ? 4 : 3);i++) {
        float x[4],y[4];
        memcpy(x,a+i*16,width); memcpy(y,b,width);
        if (four) {
            for (int j=0;j<3;j++) {
                float t=x[j]*y[0];
                memcpy(out+16*i+4*j,&t,4);
            }
            last=x[3];
            sum=((x[0]*y[1]+x[1]*y[2])+x[2]*y[3])+last;
            memcpy(out+i*16+12,&sum,4);
        } else {
            last=x[2]*y[2];
            sum=(x[0]*y[0]+x[1]*y[1])+last;
            memcpy(out+i*4,&sum,4);
        }
    }
    if (four) {
        memcpy(s,&last,4); memcpy(c->r+3,&last,4);
        c->n=c->v=0; c->z=c->c=1;
    }
    memcpy(c->r,&sum,4); memcpy(c->r+1,&last,4);
    c->r[14]=four ? 0x7b6e8 : 0x782e0;
    bbv_math_return(c,four ? 2 : 1,cost,lr);
    return 1;
}

/* D2900, D290C and D2BF8 are leaf getters in the collision traversal.
 * No cached object pointers. Keep each guest read in its original order. */
static inline void bbv_scene_get(Context *c) {
    uint32_t pc=c->r[15],lr=c->r[14];
    uint32_t value=mem_read32(c,c->r[0]+(pc==0xd290c ? 108u : 104u));
    if (pc!=0xd290c) value=mem_read32(c,value+(pc==0xd2900 ? c->r[1]*4u : 0u));
    c->r[0]=value;
    bbv_math_return(c,3,pc==0xd290c ? 2 : 3,lr);
}
#endif
