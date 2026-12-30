/* Accelerate interior ARGB4444 -> RGB565 spans in the main menu blitter.
 * End every row in guest code for its exact flags, scratch and return state.
 * Do not skip any guest instruction if execution could stop mid-row. */
static inline unsigned bbv_menu_span(Context *c, unsigned sp, unsigned dst,
        unsigned stride, unsigned y, unsigned x, unsigned sx, unsigned opacity,
        uint32_t *r10,uint32_t *r11,int32_t *budget) {
    const uint8_t *args=mem_read_span(c,sp,108);
    if (!args || opacity>16 || mem_write_span(c,sp,8)!=args) return 0;
    unsigned right=load32(args+80);
    if (right<=x || right>4096 || right-x<3 || *budget<(int32_t)((right-x)*86)) return 0;
    unsigned src=load32(args+28)+2*(load32(args+36)*load32(args+8)+sx);
    dst+=2*(stride*y+x);
    if ((src|dst)&1) return 0;
    unsigned n=right-x-1;
    unsigned room=(4096-(src&4095))/2;
    if (n>room) n=room;
    room=(4096-(dst&4095))/2;
    if (n>room) n=room;
    if (!n || dst-sp<108 || sp-dst<n*2 || src-sp<108 || sp-src<n*2) return 0;
    const uint8_t *s=mem_read_span(c,src,2*n);
    uint8_t *d=mem_write_span(c,dst,2*n);
    if (!s || !d || d!=mem_read_span(c,dst,2*n)) return 0;
    unsigned tint=load32(args+104);
    unsigned tr=load32(args+12),tg=load32(args+16),tb=load32(args+20);
    unsigned cost=54*n, last=0,old=0;
    for (unsigned i=0;i<n;i++) {
        uint16_t p,q;
        memcpy(&p,s+2*i,2);
        unsigned a=p>>12;
        if (a!=15) cost+=2;
        if (!a) continue;
        unsigned r=(p>>8)&15,g=(p>>4)&15,b=p&15;
        r=(r<<1)|(r>>3); g=(g<<2)|(g>>2); b=(b<<1)|(b>>3);
        if (tint) {
            r=(tr+(r<<4))>>4; g=(tg+(g<<4))>>4; b=(tb+(b<<4))>>4;
            if (r>31) r=31;
            if (g>63) g=63;
            if (b>31) b=31;
        }
        if (a!=15 || opacity!=16) {
            cost+=30;
            if (!opacity) continue;
            unsigned alpha=1+((a*opacity)>>4),inv=16-alpha;
            memcpy(&q,d+2*i,2);
            old=q; last=i+1;
            r=(r*alpha+(q>>11)*inv)>>4;
            g=(g*alpha+((q>>5)&63)*inv)>>4;
            b=(b*alpha+(q&31)*inv)>>4;
        }
        q=(uint16_t)((r<<11)|(g<<5)|b);
        memcpy(d+2*i,&q,2);
    }
    if (last) {
        *r10=old&31; *r11=dst+2*(last-1);
        mem_write32(c,sp,(old>>5)&63);
        mem_write32(c,sp+4,old>>11);
    }
    *budget-=(int32_t)cost;
    return n;
}
