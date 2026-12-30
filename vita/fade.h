#include "profile.h"
/* Process only mapped RGB565 pixels. Leave the last iteration in the
 * generated code for exact register, flags and instruction budget state. */
static inline uint16_t bbv_fade_pixel(uint16_t p, uint32_t scale, uint32_t color, int mode) {
    uint32_t r=p>>11, g=(p>>5)&63, b=p&31;
    if(mode==1)
        return ((r*scale>>16)<<11)|((g*scale>>16)<<5)|(b*scale>>16);
    r=(((r<<3)|(r>>2))*scale)>>16;
    g=(((g<<2)|(g>>4))*scale)>>16;
    b=(((b<<3)|(b>>2))*scale)>>16;
    uint32_t gray=(r+g+b)*0x5555u;
    if(mode==2){
        uint32_t v=gray>>18;
        return ((v>>1)<<11)|(v<<5)|(v>>1);
    }
    uint32_t bias=(gray>>16)*(65536u-color);
    return (((r*color+bias)>>19)<<11)|(((g*color+bias)>>18)<<5)|((b*color+bias)>>19);
}

static inline __attribute__((always_inline)) uint32_t bbv_fade_span(Context *c,uint32_t src,uint32_t dst,
        uint32_t start,uint32_t total,uint32_t scale,uint32_t color,int mode,uint32_t limit) {
    if ((src|dst)&1u || scale>65536 || color>65536 || start>=total ||
        src>UINT32_MAX-total*2 || dst>UINT32_MAX-total*2) return 0;
    uint32_t n=total-start-1;
    if(n>limit)n=limit;
    uint32_t done=0;
    while(done<n){
        uint32_t a=src+2*(start+done),b=dst+2*(start+done);
        uint32_t count=(4096u-(a&4095u))/2;
        uint32_t room=(4096u-(b&4095u))/2;
        if(count>room)count=room;
        if(count>n-done)count=n-done;
        const uint8_t *in=mem_read_span(c,a,count*2);
        uint8_t *out=mem_write_span(c,b,count*2);
        if(!in || !out)break;
        for(uint32_t i=0;i<count;i++){
            uint16_t p;
            memcpy(&p,in+2*i,2);
            p=bbv_fade_pixel(p,scale,color,mode);
            memcpy(out+2*i,&p,2);
        }
        done+=count;
    }
    return done;
}

/* Text width and glyph draw both use a linear search. Skip only definite
 * misses in the current guest page. Run the final comparison normally. */
static inline unsigned bbv_glyph_misses(Context *c, unsigned table, unsigned index,
        unsigned count, unsigned key, int32_t budget) {
    if (count>65536 || index>=count || count-index<3 || budget<36) return 0;
    unsigned addr=table+index*32u+28u;
    unsigned n=count-index-1;
    unsigned bytes=4096u-(addr&4095u);
    if (bytes<2 || (addr&1)) return 0;
    unsigned limit=1u+(bytes-2u)/32u;
    if(n>limit)n=limit;
    if(n>(unsigned)budget/12u-1u)n=(unsigned)budget/12u-1u;
    const uint8_t *p=mem_read_span(c,addr,32u*(n-1u)+2u);
    if(!p)return 0;
    for(unsigned i=0;i<n;i++){
        int16_t id;
        memcpy(&id,p+i*32u,2);
        if((uint32_t)(int32_t)id==key) return i;
    }
    return n;
}
