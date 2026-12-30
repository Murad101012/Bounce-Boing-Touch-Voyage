#ifndef BBV_UI_TEXT_H
#define BBV_UI_TEXT_H
#if defined(NGA_FBDEV) || !defined(BBV_UI_ATLAS_H)
#include "port_font.h"
#endif

/* Labels are generated in the BMP. Malformed input consumes at least one
 * byte, never the terminator. Missing characters become a visible '?'. */
static unsigned bbv_next_glyph(const char **src) {
    const unsigned char *p = (const unsigned char *)*src;
    unsigned cp = *p++;
    if (cp >= 0x80) {
        unsigned extra = cp >= 0xc2 && cp < 0xe0 ? 1 : cp >= 0xe0 && cp < 0xf0 ? 2 : 0;
        cp = extra == 1 ? cp & 31 : extra == 2 ? cp & 15 : '?';
        for (unsigned i = 0; i < extra; ++i) {
            if ((*p & 0xc0) != 0x80) { cp = '?'; break; }
            cp = (cp << 6) | (*p++ & 63);
        }
        if (extra == 2 && cp < 0x800) cp = '?';
    }
    *src = (const char *)p;
    if (cp >= 32 && cp <= 122) return cp - 32;
    unsigned lo = 0, hi = sizeof bbv_font / sizeof *bbv_font;
    while (lo < hi) {
        unsigned mid = (lo+hi)/2;
        if (bbv_font[mid].code < cp) lo = mid+1;
        else if (bbv_font[mid].code > cp) hi = mid;
        else return mid;
    }
    return '?' - 32;
}

static float bbv_text_width(const char *s) {
    unsigned width = 0;
    while (*s) width += bbv_font[bbv_next_glyph(&s)].width;
    return width * 0.5f;
}

static void bbv_draw_string(float x, float y, float scale, const char *s, Uint8 r, Uint8 g, Uint8 b) {
    float step = 0.5f*scale;
    y -= step;
    while (*s) {
        unsigned id = bbv_next_glyph(&s);
        float width = bbv_font[id].width * step;
        if (!id) { x += width; continue; }
#ifdef BBV_UI_ATLAS_H
        if (bbv_ui_tex) {
            if (gles_ui_count + 6 > GLES_UI_MAX_VERTS) gles_ui_flush();
            GlesVert *v = gles_ui_verts + gles_ui_count;
            gles_ui_rect(x, y, UI_TILE*step, UI_TILE*step, r, g, b, 255);
            float u = (id % UI_COLS) * UI_TILE, t = (id / UI_COLS) * UI_TILE;
            /* Clamp the linear samples to the glyph's own texel centres. */
            v[0].u = v[3].u = v[5].u = (u+0.5f) / UI_ATLAS_W;
            v[1].u = v[2].u = v[4].u = (u+UI_TILE-0.5f) / UI_ATLAS_W;
            v[0].v = v[1].v = v[3].v = (t+UI_TILE-0.5f) / UI_ATLAS_H;
            v[2].v = v[4].v = v[5].v = (t+0.5f) / UI_ATLAS_H;
            x += width;
            continue;
        }
#endif
        /* Host tests and the low-memory path need no GL texture. */
        for (int row = 0; row < UI_TILE; ++row) {
            const uint8_t *a = bbv_font[id].mask + row*UI_TILE;
            for (int col = 0; col < UI_TILE;) {
                if (a[col] < 96) { ++col; continue; }
                int start = col++;
                while (col < UI_TILE && a[col] >= 96) ++col;
#ifdef BBV_UI_ATLAS_H
                if (gles_ui_count + 6 > GLES_UI_MAX_VERTS) gles_ui_flush();
#endif
                gles_ui_rect(x+start*step, y+row*step, (col-start)*step, step, r,g,b,255);
            }
        }
        x += width;
    }
}

static void bbv_fit_text(float x, float y, float scale, float available,
                         const char *s, Uint8 r, Uint8 g, Uint8 b) {
    float w = bbv_text_width(s);
    if (w*scale > available) scale = available/w;
    bbv_draw_string(x, y, scale, s, r,g,b);
}
#endif
