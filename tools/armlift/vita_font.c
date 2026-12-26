/* Host tool for the two Cyrillic bitmap font extensions. Each file contains
 * a little-endian strip height, 66 big-endian glyph records, then 8-bit
 * palette indices. Only the new rows and metrics are stored in the VPK. */
#include <cairo/cairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

enum { W = 256, H = 256, N = 66, SIZE = 64, SCALE = 4, STRIDE = SIZE*SCALE };
static uint8_t mask[STRIDE*STRIDE], atlas[W*H], metrics[N*12];
static void be16(uint8_t *p, int n) { p[0] = n >> 8; p[1] = n; }

static void render(int medium) {
    memset(atlas, 0, sizeof(atlas));
    int x = 1, y = 1, row = 0;
    const int orig = medium ? 537 : 346, outline = medium ? 2 : 1;
    /* Brightness ramp in the white-on-navy ARGB4444 menu palettes. */
    const uint8_t ramp_m[] = {38,42,45,48,51,54,57,59,61,63,65,68,70,72,74,77};
    const uint8_t ramp_s[] = {11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26};
    const uint8_t *ramp = medium ? ramp_m : ramp_s;
    for (int i=0; i<N; ++i) {
        int cp = i == 0 ? 0x401 : (i == 65 ? 0x451 : 0x410+i-1);
        char letter[3] = { (char)(0xc0 | (cp>>6)), (char)(0x80 | (cp&63)), 0 };
        memset(mask, 0, sizeof(mask));
        cairo_surface_t *surface = cairo_image_surface_create_for_data(
            mask, CAIRO_FORMAT_A8, STRIDE, STRIDE, STRIDE);
        cairo_t *ctx = cairo_create(surface);
        cairo_scale(ctx, SCALE*(medium ? 1.16 : 0.87), SCALE);
        cairo_select_font_face(ctx, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(ctx, medium ? 15 : 12);
        cairo_move_to(ctx, 9, 32);
        cairo_show_text(ctx, letter);
        if (cairo_status(ctx)) exit(1);
        cairo_surface_flush(surface);
        cairo_destroy(ctx);
        cairo_surface_destroy(surface);
        int left=SIZE, top=SIZE, right=0, bottom=0;
        uint8_t aa[SIZE][SIZE] = {{0}};
        for (int v=0;v<SIZE;v++) for (int u=0;u<SIZE;u++) {
            int sum=0;
            for (int dy=0;dy<SCALE;dy++) for (int dx=0;dx<SCALE;dx++)
                sum+=mask[(v*SCALE+dy)*STRIDE+u*SCALE+dx];
            aa[v][u] = (sum+8)/16;
            if (aa[v][u] < 20) continue;
            if (u<left) left=u;
            if (u>right) right=u;
            if (v<top) top=v;
            if (v>bottom) bottom=v;
        }
        left-=outline; top-=outline; right+=outline; bottom+=outline;
        int gw=right-left+1, gh=bottom-top+1;
        if (gw<3 || gh<3 || left<3 || top<3 || right>=SIZE-3 || bottom>=SIZE-3) exit(2);
        if (x+gw+1>W) { x=1; y+=row+1; row=0; }
        if (y+gh+1>H) exit(3);
        uint8_t *m=metrics+12*i;
        be16(m,cp); be16(m+2,x); be16(m+4,y+orig); be16(m+6,gw);
        be16(m+8,gh); be16(m+10,32-top-(medium?2:4));
        for (int v=top;v<=bottom;v++) for (int u=left;u<=right;u++) {
            int edge=0;
            for (int dy=-outline;dy<=outline;dy++) for (int dx=-outline;dx<=outline;dx++) {
                if (dx*dx+dy*dy>outline*outline+1) continue;
                if (aa[v+dy][u+dx]>edge) edge=aa[v+dy][u+dx];
            }
            if (edge<30) continue;
            int lum=(aa[v][u]*15+127)/255;
            int index = lum ? ramp[lum] : (edge<110 ? (medium?18:8) : ramp[0]);
            atlas[(y+v-top)*W+x+u-left] = index;
        }
        if (gh>row) row=gh;
        x+=gw+1;
    }
    int height=y+row+1;
    const char *name=medium ? "vita/ru/medium.glyphs" : "vita/ru/small.glyphs";
    FILE *out=fopen(name,"wb");
    if (!out) exit(4);
    fputc(height&255,out); fputc(height>>8,out);
    if (fwrite(metrics,1,sizeof(metrics),out)!=sizeof(metrics) ||
        fwrite(atlas,W,height,out)!=(size_t)height || fclose(out)) exit(5);
    printf("%s: %d Cyrillic glyphs in %d rows\n", name,N,height);
}

int main(void) { render(0); render(1); return 0; }
