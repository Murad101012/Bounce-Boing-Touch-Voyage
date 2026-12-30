#ifndef BBV_UI_ATLAS_H
#define BBV_UI_ATLAS_H
#include "port_font.h"
enum { UI_ATLAS_W = 512, UI_ATLAS_H = 256, UI_COLS = UI_ATLAS_W/UI_TILE };
_Static_assert(sizeof bbv_font / sizeof *bbv_font <= UI_COLS*(UI_ATLAS_H/UI_TILE),
               "Settings font exceeds atlas");
static GLuint bbv_ui_tex;

static void bbv_prepare_font(void) {
    if (bbv_ui_tex) return;
    uint8_t *pixels = malloc(UI_ATLAS_W * UI_ATLAS_H * 4u);
    if (!pixels) return;
    memset(pixels, 255, UI_ATLAS_W * UI_ATLAS_H * 4u);
    /* Space (tile zero) stays white. Panel rectangles use UV (0,0). */
    for (unsigned i = 1; i < sizeof bbv_font / sizeof *bbv_font; ++i) {
        unsigned x = (i % UI_COLS) * UI_TILE, y = (i / UI_COLS) * UI_TILE;
        for (unsigned row = 0; row < UI_TILE; ++row)
            for (unsigned col = 0; col < UI_TILE; ++col)
                pixels[4*((y+row)*UI_ATLAS_W + x+col)+3] = bbv_font[i].mask[row*UI_TILE + col];
    }
    glActiveTexture(GL_TEXTURE0);
    glGenTextures(1, &bbv_ui_tex);
    if (bbv_ui_tex) {
        glBindTexture(GL_TEXTURE_2D, bbv_ui_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, UI_ATLAS_W, UI_ATLAS_H, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        if (glGetError() != GL_NO_ERROR) {
            glDeleteTextures(1, &bbv_ui_tex);
            bbv_ui_tex = 0;
        }
    }
    free(pixels);
}
#endif
