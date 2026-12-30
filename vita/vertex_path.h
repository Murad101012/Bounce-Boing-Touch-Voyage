/* Common D30FC miss: fixed-point transform, perspective and software
 * visibility mask. Guest consumers need these coordinates before GL.
 * Do all eligibility checks before writing guest memory. */
static inline uint32_t bbv_project_axis(uint32_t center,int32_t coord,
                                         uint32_t factor,unsigned shift) {
    uint64_t product=(uint64_t)((int64_t)coord*factor);
    int32_t p=(int32_t)(center-(uint32_t)((product+(1ull<<(shift-1)))>>shift));
    return (uint16_t)(p<-32768 ? -32768 : p>32767 ? 32767 : p);
}
typedef struct {
    int32_t view[3];
    uint32_t screen,mask,depth;
} BbvProjection;

/* Pure arithmetic. Both worker inputs are private snapshots. No guest
 * addresses, CPU state or rendering calls may be used in this routine. */
static inline int bbv_project(const uint8_t *m,const uint8_t *s,BbvProjection *out) {
    int32_t in[3], view[3];
    for (int i=0;i<3;i++) {
        if (m[136]) { int16_t h; memcpy(&h,s+2*i,2); in[i]=h; }
        else in[i]=(int32_t)load32(s+4*i);
    }
    for (int i=0;i<3;i++) {
        const uint8_t *row=m+72+16*i;
        uint32_t val=load32(row+12);
        for (int k=0;k<3;k++) {
            int64_t mul=(int64_t)in[k]*(int32_t)load32(row+4*k);
            val+=(uint32_t)(((uint64_t)mul+32768)>>16);
        }
        view[i]=(int32_t)val;
    }
    int32_t z=view[2];
    int clipped=z<=(int32_t)load32(m+148);
    if (z<=0 && !clipped) return 0;
    int16_t x,y;
    if (!(m[124]&64)) {
        int32_t px=(int32_t)(load32(m+48)-(uint32_t)view[0]);
        int32_t py=(int32_t)(load32(m+52)-(uint32_t)view[1]);
        x=px<-32768 ? -32768 : px>32767 ? 32767 : px;
        y=py<-32768 ? -32768 : py>32767 ? 32767 : py;
    } else {
        /* D3518 uses the near-plane reciprocal. Never divide by a
         * negative depth or zero when a triangle straddles the camera. */
        uint32_t reciprocal=clipped ? load32(m+156) : UINT32_MAX/(uint32_t)z;
        uint64_t mag=(uint64_t)reciprocal*load32(m+56);
        uint32_t hi=mag>>32;
        unsigned bits=hi ? 32u-__builtin_clz(hi) : 0;
        if (bits>=31) return 0;
        uint32_t factor=(uint32_t)(mag>>bits)>>1;
        x=bbv_project_axis(load32(m+48),view[0],factor,31-bits);
        y=bbv_project_axis(load32(m+52),view[1],factor,31-bits);
    }
    uint32_t mask=((int32_t)load32(m+44)<=x ? 8u:0u) |
                  ((int32_t)load32(m+36)>x ? 4u:0u) |
                  ((int32_t)load32(m+40)<=y ? 32u:0u) |
                  ((int32_t)load32(m+32)>y ? 16u:0u) |
                  ((int32_t)load32(m+152)<=z ? 2u:0u);
    int64_t scaled=(int64_t)(int32_t)((uint32_t)z-load32(m+148))*(int32_t)load32(m+160);
    uint32_t depth=m[130]+(uint32_t)(((uint64_t)scaled+(1u<<23))>>24);
    memcpy(out->view,view,sizeof view);
    out->screen=((uint32_t)(uint16_t)x<<16)|(uint16_t)y;
    out->mask=mask|(unsigned)clipped; out->depth=depth;
    return 1;
}
#ifdef BBV_MESH
#include "mesh_projection.h"
#endif
static inline int bbv_vertex_miss(Context *c,const uint8_t *sp) {
    if (c->budget<240 || c->depth>RECOMP_DEPTH_LIMIT-4) return 0;
    uint32_t vaddr=load32(sp), aa=load32(sp+4), ab=load32(sp+8), base=c->r[1];
    const uint8_t *m=mem_read_span(c,base,164);
    uint8_t *v=mem_write_span(c,vaddr,32), *a=mem_write_span(c,aa,1), *b=mem_write_span(c,ab,1);
    uint8_t *stack=mem_write_span(c,c->r[13]-64,64);
    if (!m || !v || !a || !b || !stack || (m[125]&2) ||
        aa-vaddr<32 || ab-vaddr<32 || aa-base<164 || ab-base<164 ||
        vaddr-base<164 || base-vaddr<32 || aa==ab) return 0;
    uint32_t src=load32(m+12)+c->r[2]*m[131];
    const uint8_t *s=mem_read_span(c,src,m[136]?6:12);
    int perspective=m[124]&64;
    if (!s || (perspective && mem_read32(c,0xcc660u)!=0x700004d0u)) return 0;
    BbvProjection out;
#ifdef BBV_MESH
    if (!bbv_mesh_take(c,m,s,&out))
#endif
    {
        if (!bbv_project(m,s,&out)) return 0;
    }
    int32_t z=out.view[2];
    uint32_t mask=out.mask, depth=out.depth;
    uint32_t packed=(depth>=65536u?65535u:depth)<<8;
    uint32_t ret=c->r[14];
    if (mask&1) {
        /* D31C0. Only write the clip word, never overwrite screen XY.
         * D3518 saves six registers. D30A4 overwrites its final spill. */
        uint32_t far_z=load32(m+152), diff=far_z-(uint32_t)z;
        uint32_t saved[]={vaddr,base,aa,ab,c->r[3],vaddr,load32(m+156),
            c->r[4],c->r[5],c->r[6],c->r[7],c->r[8],c->r[9],ret};
        memcpy(stack+8,saved,sizeof saved);
        memcpy(v+20,out.view,sizeof out.view);
        store32(v+16,c->r[3]); store32(v+8,mask<<24);
        *a &= mask; c->r[1]=*b; *b |= mask;
        c->r[0]=1; c->r[2]=(int16_t)out.screen; c->r[3]=saved[6];
        c->r[12]=load32(m+32); c->r[14]=0xd31f0;
        c->n=diff>>31; c->z=!diff; c->c=far_z>=(uint32_t)z;
        c->v=((far_z^(uint32_t)z)&(far_z^diff))>>31;
        finish(c,ret,19+10+11+4+55+12+18+(perspective ? 26 : 0)+5+5+5+22+10+2);
        return 1;
    }
    /* Preserve both saved register frames, including the later push of r4. */
    uint32_t spill[16]={vaddr,base,aa,ab,c->r[3],c->r[0],c->r[10],vaddr,
        (uint32_t)z,c->r[4],c->r[5],c->r[6],c->r[7],c->r[8],c->r[9],ret};
    memcpy(stack,spill,sizeof spill);
    memcpy(v+20,out.view,sizeof out.view);
    store32(v+16,c->r[3]); store32(v,out.screen);
    *a &= mask; *b |= mask; store32(v+8,packed|(mask<<24));
    c->r[0]=1; c->r[1]=packed; c->r[2]=m[130]; c->r[3]=z;
    c->r[12]=load32(m+32); c->r[14]=0xd3248;
    uint32_t diff=depth-65536u;
    c->n=diff>>31; c->z=diff==0; c->c=depth>=65536u;
    c->v=((depth^65536u)&(depth^diff))>>31;
    /* D3438 orthographic projection skips the reciprocal and multiply. */
#ifdef NGA_PROFILE
    extern unsigned bbv_ortho_calls;
    if (!perspective) ++bbv_ortho_calls;
#endif
    finish(c,ret,19+10+11+4+55+12+6+21+(perspective ? 2+1+26 : 0)+5+4+6+22+20+2);
    return 1;
}
