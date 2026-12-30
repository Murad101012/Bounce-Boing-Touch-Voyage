/* Exercise the real overlay independent of the phone's own text rendering. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define NGA_RU
#define HEAP_BASE 0x20000000u
#define HEAP_SIZE (96u<<20)
typedef uint8_t Uint8;
typedef unsigned GLuint;
typedef struct {float x,y,z,w,u,v,r,g,b,a;} GlesVert;
int nga_lang_ru = 1;
static unsigned id, manager=HEAP_BASE, uploads, draws, peak;
static unsigned guest_read32(uint32_t addr) {
    if (addr==0x400088u) return manager;
    if (addr==HEAP_BASE) return 0xf0988u;
    assert(addr==HEAP_BASE+0x9c);
    return id;
}
#define glActiveTexture(...) ((void)0)
#define glGenTextures(n,t) (*(t)=1)
#define glBindTexture(...) ((void)0)
#define glTexParameteri(...) ((void)0)
#define glTexImage2D(a,b,c,w,h,d,e,f,buf) upload(w,h,buf)
#define glGetError() 0
#define GL_NO_ERROR 0
#define glDeleteTextures(...) ((void)0)
#define SDL_GetWindowSizeInPixels(win,w,h) (*(w)=960, *(h)=544)
static uint8_t pixels[256][512][4];
static void upload(int w, int h, void *buf) {
    assert(w==512 && h==256);
    memcpy(pixels,buf,sizeof pixels);
    assert(pixels[0][0][3]==255);
    uploads++;
}
static int nga_gfx_mode=2, gles_enabled=1, gles_res_preset=3, gles_persp_fix=1;
static int gles_tex_linear, nga_keep_cam_dist=1, nga_fps_mode, nga_audio_muted;
static int nga_cheat_all_levels, nga_cheat_inf_health, nga_cheat_speed_mult=20, nga_cheat_jump_mult=10;
static int nga_menu_tab, nga_menu_cursor=1, nga_menu_rebind_idx=-1, nga_gp_bind[6];
static int nga_ui_row_count;
static float nga_ui_px,nga_ui_py,nga_ui_pw,nga_ui_ph,nga_ui_tab_x[3],nga_ui_tab_y;
static float nga_ui_tab_w,nga_ui_tab_h,nga_ui_row_y[10],nga_ui_row_h;
#include "staged.inc"

static void gles_ui_flush(void) {
    assert(gles_ui_count>0 && gles_ui_count%6==0);
    if ((unsigned)gles_ui_count>peak) peak=gles_ui_count;
    for (int i=0; i<gles_ui_count; i+=6) {
        GlesVert *v=gles_ui_verts+i;
        if (v[0].u==0 && v[0].v==0) continue;
        assert(v[0].v>v[2].v && v[0].u<v[2].u);
        assert(v[0].x<v[2].x && v[0].y<v[2].y);
        assert((v[0].x+1)*480>=nga_ui_px && (v[2].x+1)*480<=nga_ui_px+nga_ui_pw);
        assert((1-v[2].y)*272>=nga_ui_py && (1-v[0].y)*272<=nga_ui_py+nga_ui_ph);
        int x=(int)(v[0].u*512), y=(int)(v[2].v*256);
        assert(x>=0 && x+UI_TILE<=512 && y>=0 && y+UI_TILE<=256);
        unsigned mask=0;
        for (int row=0; row<UI_TILE; row++)
            for (int col=0; col<UI_TILE; col++) mask|=pixels[y+row][x+col][3];
        assert(mask);
    }
    ++draws;
    gles_ui_count=0;
}

int main(void) {
    static const unsigned ids[]={101,0,1,3,2,4,20,73};
    const int bindings[]={SDL_GAMEPAD_BUTTON_DPAD_UP,SDL_GAMEPAD_BUTTON_DPAD_DOWN,
        SDL_GAMEPAD_BUTTON_DPAD_LEFT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
        SDL_GAMEPAD_BUTTON_SOUTH,SDL_GAMEPAD_BUTTON_WEST};
    memcpy(nga_gp_bind,bindings,sizeof bindings);
    for (unsigned lang=0; lang<8; lang++) {
        id=ids[lang];
        assert(bbv_ui_language()==lang);
        assert(*bbv_guest_button(SDL_GAMEPAD_BUTTON_EAST));
        assert(*bbv_guest_control(UI_stick));
        for (int key=0; key<UI_COUNT; key++) {
            const char *s=bbv_ui(key);
            assert(*s);
            if (key==UI_stick || key==UI_aim) continue;
            while (*s) assert(bbv_font[bbv_next_glyph(&s)].code!='?');
        }
        for (int tab=0; tab<3; tab++) {
            nga_menu_switch_tab(tab);
            for (int pass=0; pass<6; pass++) {
                nga_menu_rebind_idx=tab==2 ? pass-1 : -1;
                nga_gfx_mode=pass%3;
                nga_fps_mode=pass%5;
                gles_tex_linear=pass%2;
                unsigned before=draws;
                nga_draw_overlay();
                assert(draws==before+1 && nga_ui_row_count==nga_menu_row_count()-1);
            }
        }
    }
    assert(uploads==1);
    id=0; nga_lang_ru=0;
    assert(!strcmp(bbv_ui(UI_title),"PORT SETTINGS"));
    manager=0; nga_lang_ru=1;
    assert(bbv_ui_language()==1);
    const char *bad="\xe2\x82";
    assert(bbv_font[bbv_next_glyph(&bad)].code=='?' && !*bad);
    printf("PASS 8 languages, %u screens, 1 upload, peak %u quads\n",draws,peak/6);
}
