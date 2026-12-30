/* Build via test_wave1.py --bench. Compare production input packing only.
 * No GPU commands, guest execution, vsync or Vita timing in this test. */
#include <time.h>
#define main check_wave1
#include "test_wave1.c"
#undef main

typedef int (*Draw)(Context *, const uint32_t *, const BbvStream *,
                    GlesVert *, float *);
static volatile unsigned result;

static double bench(Draw draw, int lit) {
    Context c={0};
    c.read_pages=c.write_pages=pages;
    uint32_t va[3];
    BbvStream s={-.125f,.25f,.125f,0.f,1.25f,0.f,lit,0};
    GlesVert v[3];
    unsigned sum=0;
    float a=-2;
    if (draw==bbv_emit_textured) s.y_cut=-.72f;
    clock_t start=clock();
    for (int i=0; i<1200000; i++) {
        for (unsigned j=0; j<3; j++) va[j]=((i+1+3*j)&255)*32;
        sum+=draw(&c,va,&s,v,&a);
        sum+=(int)(v[0].g+v[1].w+v[2].u);
    }
    result+=sum;
    return (clock()-start)*1000./CLOCKS_PER_SEC;
}

int main(void) {
    for (int i=0; i<256; i++) {
        store32(ram+i*32+4,rand());
        store32(ram+i*32+12,rand());
        store32(ram+i*32+20,rand()%65536-32768);
        store32(ram+i*32+24,rand()%65536-32768);
        store32(ram+i*32+28,rand()%10000+100);
    }
    puts("lit,reference_ms,stream_ms");
    for (int i=0; i<6; ++i) for (int lit=0; lit<2; lit++) {
        double a,b;
        if (i&1) {
            a=bench(reference,lit);
            b=bench(bbv_emit_textured,lit);
        } else {
            b=bench(bbv_emit_textured,lit);
            a=bench(reference,lit);
        }
        printf("%d,%.3f,%.3f\n",lit,a,b);
    }
}
