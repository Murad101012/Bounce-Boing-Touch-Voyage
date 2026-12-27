/* OpenGL ES 2.0 GPU renderer for NRenderer16 (works on Linux Mesa GLES2 & Android).
 * Intercepts NRenderer16's 12 screen-space triangle rasterizers (0x110796AC..0x11082B24)
 * and renders 3D geometry into a high-resolution GLES2 FBO while compositing Bounce3D's
 * 240x320 2D UI/HUD/cutscenes cleanly on top.
 */
#ifndef NGA_GLES_RENDERER_H
#define NGA_GLES_RENDERER_H
#if defined(__vita__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#ifdef _WIN32
#include "gl_win32_loader.h"
#else
#include <GLES2/gl2.h>
#endif
#include <stddef.h>
#include <SDL3/SDL.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Resolution scale presets for GPU 3D FBO:
   0 = Original (240x320), 1 = 50% (Fast), 2 = 75% (Balanced), 3 = Native (default). */
static SDL_GLContext gles_ctx;
static int gles_res_preset = 3;    /* Default: Native Window Resolution */
static uint32_t gles_fbo_w = 480u;
static uint32_t gles_fbo_h = 640u;
static uint32_t gles_2d_w = 240u;
static uint32_t gles_2d_h = 320u;
static int gles_tex_linear = 1;    /* 1 = Linear filtering, 0 = Nearest */

/* GL objects */
static GLuint gles_prog_3d;        /* Opaque 3D shader (no discard -> hardware Early-Z) */
static GLuint gles_prog_3d_ck;     /* Color-key 3D shader (alpha cutout discard) */
static GLuint gles_prog_2d;
static GLuint gles_fbo;
static GLuint gles_fbo_color;
static GLuint gles_fbo_depth;
static GLuint gles_tex_2d;         /* 240x320 RGBA8888 2D/HUD overlay texture */
static GLuint gles_tex_white;      /* 1x1 white fallback texture */
static GLuint gles_eye_tex;        /* eye_texture_more.ntx (for pupil depth bias) */
static GLuint gles_wm_sign_bt_tex; /* wm_sign_bt.ntx (world map floating sign) */
static GLuint gles_wm_sign_bbv_tex;/* wm_sign_bbv.ntx (world map floating sign) */

typedef void (*GlesDiscardFbFn)(GLenum target, GLsizei numAttachments, const GLenum *attachments);
static GlesDiscardFbFn gles_discard_fb;

/* 3D shader locations (opaque + colorkey) */
static GLint gles_u_tex;
static GLint gles_u_tex_scale;
static GLint gles_u_tex_add;
static GLint gles_u_alpha;
static GLint gles_ck_u_tex;
static GLint gles_ck_u_tex_scale;
static GLint gles_ck_u_tex_add;
static GLint gles_ck_u_alpha;

/* 2D/UI shader locations */
static GLint gles_2d_u_tex;
static GLint gles_2d_u_use_tex;
static GLint gles_2d_u_tint;

/* Per-frame GPU 2D sprite queue (captured from FUN_0003d878 for true ARGB4444 alpha blending). */
#define GLES_MAX_2D_SPRITES 512
typedef struct {
    GLuint gl_tex;
    float x0, y0, x1, y1; /* NDC */
    float u0, v0, u1, v1;
    float alpha;
    float tr, tg, tb;     /* additive tint */
    int additive;
} Gles2DSprite;
static Gles2DSprite gles_2d_sprites[GLES_MAX_2D_SPRITES];
static int gles_2d_sprite_count;

/* ARGB4444 2D sprite texture cache */
#define GLES_2D_TEX_CACHE 128
typedef struct {
    uint32_t pixels;
    uint32_t w, h;
    uint32_t hash;
    GLuint gl_tex;
    uint32_t last_use;
    uint8_t filter_lin;
} Gles2DTexEntry;
static Gles2DTexEntry gles_2d_tex_cache[GLES_2D_TEX_CACHE];
static uint32_t gles_2d_tex_tick;

/* Per-frame state */
static int gles_frame_tris;
/* Per-batch view transform. The CPU path remains available on shader failure. */
static int bbv_gpu;
static GLint bbv_xy[2], bbv_depth[2];
static float bbv_view[8];
static float gles_frame_max_y = -2.0f;
static int gles_death_scene_active;
/* Active Scene::postRender (0x00035F74) transition captured for GLES compositing:
   1=fade_out, 2=fade_in, 3=iris_out (closing circle), 4=iris_in (opening circle). */
static int   gles_trans_type;
static float gles_trans_cx;
static float gles_trans_cy;
static float gles_trans_t;
static float gles_trans_dur;
/* WorldMap / LoadingScreen: zoom ONLY the backdrop image (the sky quad
   drawn into the FBO before 3D, and full-frame 2D sprites), not the
   whole composite. Set per frame by the harness. gles_bg_crop_top:
   fraction of the vertical overflow cropped from the TOP of the
   picture (0.5 = centered; >0.5 shows more of the bottom). Envs:
   NGA_BG_ZOOM (default 1.6), NGA_BG_CROP_TOP (default 0.70). */
static int gles_bg_zoom_cover;
static float gles_bg_crop_top = 0.70f;
static float gles_bg_zoom = 1.6f;
static float gles_bg_stretch = 0.0f; /* 0 = auto from fb width */
static void gles_bg_zoom_params(float *z, float *crop) {
    static int checked = 0;
    if (!checked) {
        checked = 1;
        const char *e = getenv("NGA_BG_CROP_TOP");
        if (e) { float v = (float)atof(e); if (v >= 0.0f && v <= 1.0f) gles_bg_crop_top = v; }
        e = getenv("NGA_BG_ZOOM");
        if (e) { float v = (float)atof(e); if (v >= 1.0f && v <= 3.0f) gles_bg_zoom = v; }
        e = getenv("NGA_BG_STRETCH");
        if (e) { float v = (float)atof(e); if (v >= 1.0f && v <= 3.0f) gles_bg_stretch = v; }
    }
    *z = gles_bg_zoom; *crop = gles_bg_crop_top;
}
/* Horizontal scale for the backdrop: the uniform zoom (sy) alone closes
   ~70% of the side gaps; stretch X beyond it so the portrait content
   (240 logical px wide inside a wider fb) fills the width completely.
   Auto: sx = max(sy, fb_w/240 * 1.02). NGA_BG_STRETCH overrides as a
   multiplier on sy. */
static float gles_bg_sx_for(float sy, uint32_t fb_w) {
    float z, crop;
    gles_bg_zoom_params(&z, &crop);
    if (gles_bg_stretch > 0.0f) return sy * gles_bg_stretch;
    float need = (float)fb_w / 240.0f * 1.02f;
    return need > sy ? need : sy;
}
static int gles_had_3d_scene;
static int gles_pending_clear;
static uint32_t gles_clear_argb = 0xFF000000u;
static int gles_clear_z = 1;
static int gles_sentinel_active;
static const uint16_t GLES_SENTINEL = 0x0001u;

/* Vertex batching */
typedef struct {
    float x, y, z, w;
    float u, v;
    float r, g, b, a;
} GlesVert;

static int gles_persp_fix = 1; /* 1=Modern (8x subpixel + perspective UVs), 0=Original */
static uint32_t gles_active_vp_scale = 1u;
static float gles_near_p = 32.0f, gles_far_p = 26384.0f;
static char gles_renderer_name[128] = "UNKNOWN";
static char gles_renderer_short[64] = "OpenGL ES";
static char gles_vendor_name[64] = "";

#define GLES_MAX_VERTS 24576
#define GLES_VBO_RING 64
static GlesVert gles_verts[GLES_MAX_VERTS];
static int gles_vert_count;
static GLuint gles_vbos[GLES_VBO_RING];
static int gles_vbo_idx;

/* Tracked GL batch state */
typedef struct {
    GLuint tex;
    uint32_t flags;
    uint32_t depth_func;
    uint32_t tex_env;
    uint32_t blend_src;
    uint32_t blend_dst;
    int valid;
} GlesBatchState;

static GlesBatchState gles_state;

/* Texture cache */
#define GLES_TEX_CACHE_SIZE 256
typedef struct {
    uint32_t tex_data;
    uint32_t palette;
    uint32_t tw, th;
    uint8_t is_8bit;
    uint8_t colorkey;
    uint8_t filter_lin;
    uint32_t hash;
    GLuint gl_tex;
    uint32_t last_use;
} GlesTexEntry;

static GlesTexEntry gles_tex_cache[GLES_TEX_CACHE_SIZE];
static uint32_t gles_tex_tick;

#ifdef __vita__
#include <psp2/kernel/sysmem.h>
#include "gpu_memory.h"

static void gles_memory_snapshot(const char *event) {
    (void)event;
    if (gles_ready) vita_sample_vram(vglMemTotal(VGL_MEM_VRAM), vglMemFree(VGL_MEM_VRAM));
}
#endif

static inline uint32_t gles_rgb565_to_rgba8888(uint16_t px, uint8_t a) {
    uint32_t r = (px >> 11) & 0x1Fu;
    uint32_t g = (px >> 5) & 0x3Fu;
    uint32_t b = px & 0x1Fu;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return r | (g << 8) | (b << 16) | ((uint32_t)a << 24);
}

/* Skip whole transparent runs before writing the first overlay pixel.
   A completely empty overlay needs neither a staging buffer clear nor an upload. */
static inline uint32_t gles_skip_empty(const uint16_t *src, uint32_t count) {
    const uint64_t blank = GLES_SENTINEL * UINT64_C(0x0001000100010001);
    uint32_t k = 0;
#if defined(__vita__) && defined(__ARM_NEON)
    const uint16x8_t empty = vdupq_n_u16(GLES_SENTINEL);
    for (; k + 32 <= count; k += 32) {
        uint16x8_t a = veorq_u16(vld1q_u16(src+k), empty);
        uint16x8_t b = veorq_u16(vld1q_u16(src+k+8), empty);
        uint16x8_t c = veorq_u16(vld1q_u16(src+k+16), empty);
        uint16x8_t d = veorq_u16(vld1q_u16(src+k+24), empty);
        uint16x8_t bits = vorrq_u16(vorrq_u16(a,b), vorrq_u16(c,d));
        if (vget_lane_u64(vreinterpret_u64_u16(vorr_u16(vget_low_u16(bits),vget_high_u16(bits))),0)) break;
    }
#endif
    if (((uintptr_t)src & 7u) == 0) {
        for (; k + 4u <= count; k += 4u) {
            uint64_t group;
            memcpy(&group, src + k, 8);
            if (group != blank) break;
        }
    }
    while (k < count && src[k] == GLES_SENTINEL) ++k;
    return k;
}

/* Use integer vectorisation for fills without changing guest FP behaviour. */
#if defined(__vita__) && defined(__GNUC__)
__attribute__((optimize("O3")))
#endif
static uint32_t gles_decode_2d(uint32_t *restrict dst, const uint16_t *restrict src, uint32_t n) {
    uint32_t dark = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint16_t px = src[i];
        dark += (px == 0 || px == GLES_SENTINEL);
        dst[i] = gles_rgb565_to_rgba8888(px, 255);
    }
    return dark;
}

#ifdef __vita__
#include "frame_jobs.h"
#endif

static GLuint gles_compile_shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {0};
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "gles: shader compile error: %s\n", log);
        nga_logf("shader compile error (0x%X): %s", type, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint gles_link_program(const char *vsrc, const char *fsrc, int is_3d) {
    GLuint vs = gles_compile_shader(GL_VERTEX_SHADER, vsrc);
    GLuint fs = gles_compile_shader(GL_FRAGMENT_SHADER, fsrc);
    if (!vs || !fs) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "aPos");
    glBindAttribLocation(p, 1, "aUV");
    glBindAttribLocation(p, 2, "aCol");
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512] = {0};
        glGetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "gles: program link error: %s\n", log);
        nga_logf("program link error (%s): %s", is_3d ? "3D" : "2D", log);
        glDeleteProgram(p);
        return 0;
    }
    (void)is_3d;
    return p;
}

static void gles_draw_quad_2d_tint_ex(GLuint tex, int flip_y, int blend, float tint, float sx, float sy, float oy);

static void gles_recreate_fbo(uint32_t w, uint32_t h) {
    if (!gles_ready) return;
#ifdef __vita__
    gles_memory_snapshot("before-fbo");
#endif
    GLuint old_tex = gles_fbo_color;
    uint32_t old_w = gles_fbo_w, old_h = gles_fbo_h;
    gles_fbo_w = w;
    gles_fbo_h = h;
    if (gles_fbo_depth) { glDeleteRenderbuffers(1, &gles_fbo_depth); gles_fbo_depth = 0; }
    gles_fbo_color = 0;
    if (!gles_fbo) glGenFramebuffers(1, &gles_fbo);

    glBindFramebuffer(GL_FRAMEBUFFER, gles_fbo);

    glGenTextures(1, &gles_fbo_color);
    glBindTexture(GL_TEXTURE_2D, gles_fbo_color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gles_fbo_color, 0);

    glGenRenderbuffers(1, &gles_fbo_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, gles_fbo_depth);
#ifndef GL_DEPTH_COMPONENT24_OES
#define GL_DEPTH_COMPONENT24_OES 0x81A6
#endif
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24_OES, (GLsizei)w, (GLsizei)h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gles_fbo_depth);

    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, (GLsizei)w, (GLsizei)h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gles_fbo_depth);
        st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    }
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "gles: FBO incomplete (0x%X)\n", st);
        nga_logf("FBO incomplete (0x%X) %ux%u", st, w, h);
#ifdef __vita__
        gles_memory_snapshot("failed-fbo");
        vita_error("Ошибка создания буфера кадра FluxGL.");
        exit(1);
#endif
    }
    glViewport(0, 0, (GLsizei)w, (GLsizei)h);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    /* Preserve the previous 3D frame on resize so the in-game Pause Menu
       background doesn't turn black when the window is resized. */
    if (old_tex && old_w > 0u && old_h > 0u && gles_had_3d_scene && gles_prog_2d) {
        glBindTexture(GL_TEXTURE_2D, old_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
        gles_draw_quad_2d_tint_ex(old_tex, 1, 0, 1.0f, 1.0f, 1.0f, 0.0f);
    }
#ifdef __vita__
    gles_memory_snapshot("new-fbo");
#endif
    if (old_tex) glDeleteTextures(1, &old_tex);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void gles_recreate_2d_tex(uint32_t w, uint32_t h) {
    if (!gles_ready || (gles_tex_2d && gles_2d_w == w && gles_2d_h == h)) return;
    gles_2d_w = w;
    gles_2d_h = h;
    if (!gles_tex_2d) glGenTextures(1, &gles_tex_2d);
    glBindTexture(GL_TEXTURE_2D, gles_tex_2d);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static void gles_update_fbo_for_window(SDL_Window *win, uint32_t log_w, uint32_t log_h) {
    if (!gles_ready || !win) return;
    int ww = 480, wh = 640;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    if (ww < 64) ww = 64;
    if (wh < 64) wh = 64;
    uint32_t fw, fh;
    if (gles_res_preset == 3) {
        fw = (uint32_t)ww;
        fh = (uint32_t)wh;
    } else if (gles_res_preset == 2) {
        fw = (uint32_t)((ww * 3 + 2) / 4);
        fh = (uint32_t)((wh * 3 + 2) / 4);
    } else if (gles_res_preset == 1) {
        fw = (uint32_t)((ww + 1) / 2);
        fh = (uint32_t)((wh + 1) / 2);
    } else {
        fw = log_w;
        fh = log_h;
    }
    if (fw < 64u) fw = 64u;
    if (fh < 64u) fh = 64u;
    if (fw > 3840u) fw = 3840u;
    if (fh > 2160u) fh = 2160u;
    if (fw != gles_fbo_w || fh != gles_fbo_h || !gles_fbo) {
        gles_recreate_fbo(fw, fh);
    }
    gles_recreate_2d_tex(log_w, log_h);
}

static int gles_init_gl(SDL_Window *win, uint32_t log_w, uint32_t log_h) {
    if (gles_ready) return 1;
    gles_ctx = SDL_GL_CreateContext(win);
    if (!gles_ctx) {
        fprintf(stderr, "gles: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        return 0;
    }
    SDL_GL_MakeCurrent(win, gles_ctx);
#ifdef _WIN32
    if (!nga_load_win32_gl()) {
        fprintf(stderr, "gles: failed to load OpenGL 2.0 functions\n");
        return 0;
    }
#endif
    SDL_GL_SetSwapInterval(0);

    const char *bbv_vs =
        "uniform vec4 uView;\n        uniform vec4 uDepth;\n        attribute vec4 aPos;\n"
        "attribute vec2 aUV;\n"
        "attribute vec4 aCol;\n"
        "varying vec2 vUV;\n"
        "varying vec4 vCol;\n"
        "void main() {\n"
        "  vUV = aUV;\n"
        "  vCol = aCol;\n"
        "  if (aCol.a < 0.5) {\n"
        "    vUV = aUV * (1.0 / 4096.0);\n"
        "    if (aCol.a < -0.5) vCol = vec4(aCol.rgb * (1.0 / 255.0), 1.0);\n"
        "    float z = clamp(aPos.z, uDepth.z, uDepth.w);\n"
        "    vec2 xy = aPos.xy * uView.xy + uView.zw * aPos.w;\n"
        "    gl_Position = vec4(xy, (uDepth.x + uDepth.y / z) * aPos.w, aPos.w);\n"
        "  } else {\n"
        "    gl_Position = vec4(aPos.xyz * aPos.w, aPos.w);\n"
        "  }\n"
        "}\n";

    const char *vsrc_3d =
        "attribute vec4 aPos;\n"
        "attribute vec2 aUV;\n"
        "attribute vec4 aCol;\n"
        "varying vec2 vUV;\n"
        "varying vec4 vCol;\n"
        "void main() {\n"
        "  vUV = aUV;\n"
        "  vCol = aCol;\n"
        "  gl_Position = vec4(aPos.xy * aPos.w, aPos.z * aPos.w, aPos.w);\n"
        "}\n";

    const char *fsrc_3d =
        "#ifdef GL_ES\n"
        "precision mediump float;\n"
        "#endif\n"
        "uniform sampler2D uTex;\n"
        "uniform float uTexScale;\n"
        "uniform float uTexAdd;\n"
        "uniform vec2 uAlpha;\n"
        "varying vec2 vUV;\n"
        "varying vec4 vCol;\n"
        "void main() {\n"
        "  vec3 t = texture2D(uTex, vUV).rgb;\n"
        "  vec3 rgb = t * (vCol.rgb * uTexScale + vec3(uTexAdd)) + vCol.rgb * uTexAdd;\n"
        "  gl_FragColor = vec4(clamp(rgb, 0.0, 1.0) * uAlpha.y, uAlpha.x);\n"
        "}\n";

    const char *fsrc_3d_ck =
        "#ifdef GL_ES\n"
        "precision mediump float;\n"
        "#endif\n"
        "uniform sampler2D uTex;\n"
        "uniform float uTexScale;\n"
        "uniform float uTexAdd;\n"
        "uniform vec2 uAlpha;\n"
        "varying vec2 vUV;\n"
        "varying vec4 vCol;\n"
        "void main() {\n"
        "  vec4 t = texture2D(uTex, vUV);\n"
        "  if (t.a < 0.5) discard;\n"
        "  vec3 rgb = t.rgb * (vCol.rgb * uTexScale + vec3(uTexAdd)) + vCol.rgb * uTexAdd;\n"
        "  gl_FragColor = vec4(clamp(rgb, 0.0, 1.0) * uAlpha.y, uAlpha.x);\n"
        "}\n";

    const char *vsrc_2d =
        "attribute vec3 aPos;\n"
        "attribute vec2 aUV;\n"
        "attribute vec4 aCol;\n"
        "varying vec2 vUV;\n"
        "varying vec4 vCol;\n"
        "void main() {\n"
        "  vUV = aUV;\n"
        "  vCol = aCol;\n"
        "  gl_Position = vec4(aPos.xy, 0.0, 1.0);\n"
        "}\n";

    const char *fsrc_2d =
        "#ifdef GL_ES\n"
        "precision mediump float;\n"
        "#endif\n"
        "uniform sampler2D uTex;\n"
        "uniform int uUseTex;\n"
        "uniform vec3 uTint;\n"
        "varying vec2 vUV;\n"
        "varying vec4 vCol;\n"
        "void main() {\n"
        "  vec4 c = (uUseTex != 0) ? texture2D(uTex, vUV) : vec4(1.0);\n"
        "  c.rgb = clamp(c.rgb * vCol.rgb + uTint, 0.0, 1.0);\n"
        "  c.a *= vCol.a;\n"
        "  gl_FragColor = c;\n"
        "}\n";

#ifdef __vita__
    gles_prog_3d = gles_link_program(bbv_vs, fsrc_3d, 1);
    gles_prog_3d_ck = gles_link_program(bbv_vs, fsrc_3d_ck, 1);
    if (gles_prog_3d && gles_prog_3d_ck) {
        bbv_gpu = 1;
        for (int k = 0; k < 2; ++k) {
            GLuint prog = k ? gles_prog_3d_ck : gles_prog_3d;
            bbv_xy[k] = glGetUniformLocation(prog, "uView");
            bbv_depth[k] = glGetUniformLocation(prog, "uDepth");
            if (bbv_xy[k] == -1 || bbv_depth[k] == -1) bbv_gpu = 0;
        }
    }
    nga_logf("GPU projection=%d", bbv_gpu);
    if (!bbv_gpu) {
        if (gles_prog_3d) glDeleteProgram(gles_prog_3d);
        if (gles_prog_3d_ck) glDeleteProgram(gles_prog_3d_ck);
    }
#endif
    if (!bbv_gpu) {
    gles_prog_3d = gles_link_program(vsrc_3d, fsrc_3d, 1);
    gles_prog_3d_ck = gles_link_program(vsrc_3d, fsrc_3d_ck, 1);
    }
    gles_prog_2d = gles_link_program(vsrc_2d, fsrc_2d, 0);
    if (!gles_prog_3d || !gles_prog_3d_ck || !gles_prog_2d) return 0;

    gles_u_tex       = glGetUniformLocation(gles_prog_3d, "uTex");
    gles_u_tex_scale = glGetUniformLocation(gles_prog_3d, "uTexScale");
    gles_u_tex_add   = glGetUniformLocation(gles_prog_3d, "uTexAdd");
    gles_u_alpha     = glGetUniformLocation(gles_prog_3d, "uAlpha");

    gles_ck_u_tex       = glGetUniformLocation(gles_prog_3d_ck, "uTex");
    gles_ck_u_tex_scale = glGetUniformLocation(gles_prog_3d_ck, "uTexScale");
    gles_ck_u_tex_add   = glGetUniformLocation(gles_prog_3d_ck, "uTexAdd");
    gles_ck_u_alpha     = glGetUniformLocation(gles_prog_3d_ck, "uAlpha");

    gles_2d_u_tex     = glGetUniformLocation(gles_prog_2d, "uTex");
    gles_2d_u_use_tex = glGetUniformLocation(gles_prog_2d, "uUseTex");
    gles_2d_u_tint    = glGetUniformLocation(gles_prog_2d, "uTint");

    gles_discard_fb = (GlesDiscardFbFn)SDL_GL_GetProcAddress("glDiscardFramebufferEXT");
    if (!gles_discard_fb) {
        gles_discard_fb = (GlesDiscardFbFn)SDL_GL_GetProcAddress("glInvalidateFramebuffer");
    }

    /* 1x1 white texture */
    uint32_t white = 0xFFFFFFFFu;
    glGenTextures(1, &gles_tex_white);
    glGenBuffers(GLES_VBO_RING, gles_vbos);
    glBindTexture(GL_TEXTURE_2D, gles_tex_white);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    /* 240x320 2D/HUD texture */
    glGenTextures(1, &gles_tex_2d);
    glBindTexture(GL_TEXTURE_2D, gles_tex_2d);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 240, 320, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    const char *res_env = getenv("NGA_RES");
    if (res_env && res_env[0] >= '0' && res_env[0] <= '3') {
        gles_res_preset = res_env[0] - '0';
    }
    if (getenv("NGA_SW") && atoi(getenv("NGA_SW")) != 0) gles_enabled = 0;

    gles_ready = 1;
    gles_update_fbo_for_window(win, log_w, log_h);
    const char *gl_ver = (const char *)glGetString(GL_VERSION);
    const char *gl_ren = (const char *)glGetString(GL_RENDERER);
    const char *gl_ven = (const char *)glGetString(GL_VENDOR);
    snprintf(gles_renderer_name, sizeof(gles_renderer_name), "%s", gl_ren ? gl_ren : "UNKNOWN");
    snprintf(gles_vendor_name, sizeof(gles_vendor_name), "%s", gl_ven ? gl_ven : "");
    /* Trim verbose driver suffixes like "/PCIe/SSE2" for clean UI/title display. */
    snprintf(gles_renderer_short, sizeof(gles_renderer_short), "%s", gles_renderer_name);
    char *slash = strchr(gles_renderer_short, '/');
    if (slash && slash > gles_renderer_short + 4) *slash = '\0';
    if (strlen(gles_renderer_short) > 42) gles_renderer_short[42] = '\0';
    fprintf(stderr, "gles: %s (%s) FBO=%ux%u logical=%ux%u\n",
            gl_ver ? gl_ver : "?", gles_renderer_name, gles_fbo_w, gles_fbo_h, log_w, log_h);
    return 1;
}

static GLenum gles_map_depth_func(uint32_t df) {
    switch (df) {
    case 1: return GL_GEQUAL;
    case 2: return GL_LEQUAL;
    case 3: return GL_GREATER;
    case 4: return GL_LEQUAL; /* Coplanar pupils/decals drawn after base mesh win depth ties */
    case 5: return GL_EQUAL;
    case 6: return GL_NOTEQUAL;
    default: return GL_ALWAYS;
    }
}

static void gles_flush_batch(void) {
    if (!gles_ready || gles_vert_count == 0) return;

    glBindFramebuffer(GL_FRAMEBUFFER, gles_fbo);
    glViewport(0, 0, (GLsizei)gles_fbo_w, (GLsizei)gles_fbo_h);

    uint32_t f = gles_state.flags;
    int use_tex = (f & 0x10u) && gles_state.tex != 0;
    int use_ck = ((f & 0x20u) != 0) && use_tex;
    glUseProgram(use_ck ? gles_prog_3d_ck : gles_prog_3d);
#ifdef __vita__
    if (bbv_gpu) {
        glUniform4fv(bbv_xy[!!use_ck], 1, bbv_view);
        glUniform4fv(bbv_depth[!!use_ck], 1, bbv_view + 4);
    }
#endif
    if (f & 0x1u) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(gles_map_depth_func(gles_state.depth_func));
    } else {
        glDisable(GL_DEPTH_TEST);
    }
    glDepthMask((f & 0x2u) ? GL_TRUE : GL_FALSE);
    /* NRenderer16 flag 0x400 = two-sided (CULL_NONE); when clear, all 12
       NRenderer16 rasterizers cull back-facing (CW in OpenGL NDC) triangles. */
    if (f & 0x400u) {
        glDisable(GL_CULL_FACE);
    } else {
        glEnable(GL_CULL_FACE);
        glFrontFace(GL_CCW);
        glCullFace(GL_BACK);
    }

    float src_alpha = 1.0f, rgb_scale = 1.0f;
    if (f & 0x8000u) {
        glEnable(GL_BLEND);
        uint32_t sf = gles_state.blend_src;
        uint32_t df = gles_state.blend_dst;
        GLenum gl_sf = GL_ONE, gl_df = GL_ZERO;
        float const_a = 1.0f;
        if (sf <= 0x100u) {
            src_alpha = (float)sf / 256.0f;
            gl_sf = GL_SRC_ALPHA;
        } else if (sf == 0x102u) {
            gl_sf = GL_ONE_MINUS_DST_COLOR;
        } else {
            gl_sf = GL_DST_COLOR;
        }
        if (df <= 0x100u) {
            const_a = (float)df / 256.0f;
#ifdef __vita__
            /* GXM lacks constant blend factors. Carry the destination factor
               in source alpha and apply any constant source factor after clamp. */
            if (sf <= 0x100u) {
                rgb_scale = src_alpha;
                gl_sf = GL_ONE;
            }
            src_alpha = const_a;
            gl_df = GL_SRC_ALPHA;
#else
            gl_df = GL_CONSTANT_ALPHA;
#endif
        } else if (df == 0x102u) {
            gl_df = GL_ONE_MINUS_SRC_COLOR;
        } else {
            gl_df = GL_SRC_COLOR;
        }
#ifndef __vita__
        glBlendColor(0.0f, 0.0f, 0.0f, const_a);
#endif
        glBlendFunc(gl_sf, gl_df);
    } else {
        glDisable(GL_BLEND);
    }

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, use_tex ? gles_state.tex : gles_tex_white);

    float tex_scale = 1.0f, tex_add = 0.0f;
    if (use_tex) {
        if (gles_state.tex_env == 1u) {
            tex_scale = 2.0f;
        } else if (gles_state.tex_env == 2u) {
            tex_scale = 0.0f;
            tex_add = 1.0f;
        }
    }
    if (use_ck) {
        glUniform1i(gles_ck_u_tex, 0);
        glUniform1f(gles_ck_u_tex_scale, tex_scale);
        glUniform1f(gles_ck_u_tex_add, tex_add);
        glUniform2f(gles_ck_u_alpha, src_alpha, rgb_scale);
    } else {
        glUniform1i(gles_u_tex, 0);
        glUniform1f(gles_u_tex_scale, tex_scale);
        glUniform1f(gles_u_tex_add, tex_add);
        glUniform2f(gles_u_alpha, src_alpha, rgb_scale);
    }

    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    GLuint vbo = gles_vbos[gles_vbo_idx];
    gles_vbo_idx = (gles_vbo_idx + 1) & (GLES_VBO_RING - 1);
    if (vbo) {
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)gles_vert_count * sizeof(GlesVert)), gles_verts, GL_STREAM_DRAW);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), (const void *)offsetof(GlesVert, x));
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GlesVert), (const void *)offsetof(GlesVert, u));
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), (const void *)offsetof(GlesVert, r));
        glDrawArrays(GL_TRIANGLES, 0, gles_vert_count);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    } else {
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &gles_verts[0].x);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &gles_verts[0].u);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &gles_verts[0].r);
        glDrawArrays(GL_TRIANGLES, 0, gles_vert_count);
    }
    gles_vert_count = 0;
}

static inline uint8_t gles_fast_read8(Context *ctx, uint32_t addr) {
    uint8_t *p = read_pages[addr >> PAGE_SHIFT];
    return __builtin_expect(p != NULL, 1) ? p[addr & (PAGE_SIZE - 1u)] : host_read8(ctx, addr);
}

static uint32_t gles_hash_tex(Context *ctx, uint32_t tex_data, uint32_t palette, uint32_t tw, uint32_t th, int is_8bit) {
    uint32_t h = 2166136261u ^ tw ^ (th << 10) ^ ((uint32_t)is_8bit << 20);
    h *= 16777619u;
    uint32_t nbytes = tw * th * (is_8bit ? 1u : 2u);
    uint32_t step = nbytes > 64u ? (nbytes >> 6) : 1u;
    for (uint32_t i = 0; i < nbytes; i += step) {
        h ^= gles_fast_read8(ctx, tex_data + i);
        h *= 16777619u;
    }
    if (is_8bit && palette) {
        for (uint32_t i = 0; i < 512u; i += 16u) {
            h ^= gles_fast_read8(ctx, palette + i);
            h *= 16777619u;
        }
    }
    return h;
}

static uint32_t gles_tex_hash_frame = 1u;
static uint32_t gles_tex_cache_frame[GLES_TEX_CACHE_SIZE];
static GLuint gles_get_texture(Context *ctx, uint32_t tex_data, uint32_t palette, uint32_t tw, uint32_t th, int is_8bit, int colorkey) {
    if (!tex_data || tw == 0 || th == 0 || tw > 512 || th > 512) return 0;
    if (is_8bit && !palette) return 0;
    gles_tex_tick++;
    uint8_t want_lin = (uint8_t)(gles_tex_linear && !colorkey);
    static int last_slot = 0;
    {
        GlesTexEntry *le = &gles_tex_cache[last_slot];
        if (le->gl_tex && le->tex_data == tex_data && le->palette == palette && le->tw == tw && le->th == th &&
            le->is_8bit == (uint8_t)is_8bit && le->colorkey == (uint8_t)colorkey &&
            gles_tex_cache_frame[last_slot] == gles_tex_hash_frame) {
            le->last_use = gles_tex_tick;
            if (le->filter_lin != want_lin) {
                glBindTexture(GL_TEXTURE_2D, le->gl_tex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                le->filter_lin = want_lin;
            }
            return le->gl_tex;
        }
    }
    /* Если слот уже в кэше с тем же ключом и проверен в этом кадре — не пересчитываем хэш */
    for (int i = 0; i < GLES_TEX_CACHE_SIZE; i++) {
        GlesTexEntry *e = &gles_tex_cache[i];
        if (e->gl_tex && gles_tex_cache_frame[i] == gles_tex_hash_frame &&
            e->tex_data == tex_data && e->palette == palette && e->tw == tw && e->th == th &&
            e->is_8bit == (uint8_t)is_8bit && e->colorkey == (uint8_t)colorkey) {
            e->last_use = gles_tex_tick;
            last_slot = i;
            if (e->filter_lin != want_lin &&
                e->gl_tex != gles_wm_sign_bt_tex && e->gl_tex != gles_wm_sign_bbv_tex) {
                glBindTexture(GL_TEXTURE_2D, e->gl_tex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                e->filter_lin = want_lin;
            }
            return e->gl_tex;
        }
    }
    uint32_t hash = gles_hash_tex(ctx, tex_data, palette, tw, th, is_8bit);
    {
        GlesTexEntry *le = &gles_tex_cache[last_slot];
        if (le->gl_tex && le->tex_data == tex_data && le->palette == palette && le->tw == tw && le->th == th &&
            le->is_8bit == (uint8_t)is_8bit && le->colorkey == (uint8_t)colorkey && le->hash == hash) {
            gles_tex_cache_frame[last_slot] = gles_tex_hash_frame;
            le->last_use = gles_tex_tick;
            if (le->filter_lin != want_lin) {
                glBindTexture(GL_TEXTURE_2D, le->gl_tex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                le->filter_lin = want_lin;
            }
            return le->gl_tex;
        }
    }
    int free_idx = -1, lru_idx = 0;
    uint32_t lru_tick = 0xFFFFFFFFu;

    for (int i = 0; i < GLES_TEX_CACHE_SIZE; i++) {
        GlesTexEntry *e = &gles_tex_cache[i];
        if (e->gl_tex) {
            if (e->tex_data == tex_data && e->palette == palette && e->tw == tw && e->th == th &&
                e->is_8bit == (uint8_t)is_8bit && e->colorkey == (uint8_t)colorkey && e->hash == hash) {
                e->last_use = gles_tex_tick;
                gles_tex_cache_frame[i] = gles_tex_hash_frame;
                last_slot = i;
                if (e->filter_lin != want_lin &&
                    e->gl_tex != gles_wm_sign_bt_tex && e->gl_tex != gles_wm_sign_bbv_tex) {
                    glBindTexture(GL_TEXTURE_2D, e->gl_tex);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                    e->filter_lin = want_lin;
                }
                return e->gl_tex;
            }
            if (e->last_use < lru_tick) { lru_tick = e->last_use; lru_idx = i; }
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }

    int slot = free_idx >= 0 ? free_idx : lru_idx;
    GlesTexEntry *e = &gles_tex_cache[slot];
    if (!e->gl_tex) glGenTextures(1, &e->gl_tex);

    static uint32_t rgba[512 * 512];
    uint32_t npix = tw * th;
    if (is_8bit) {
        uint16_t pal[256];
        for (uint32_t i = 0; i < 256u; i++) {
            uint32_t a = palette + i * 2u;
            pal[i] = (uint16_t)(host_read8(ctx, a) | ((uint16_t)host_read8(ctx, a + 1u) << 8));
        }
        for (uint32_t i = 0; i < npix; i++) {
            uint8_t idx = host_read8(ctx, tex_data + i);
            uint8_t alpha = (colorkey && idx == 0) ? 0u : 255u;
            rgba[i] = gles_rgb565_to_rgba8888(pal[idx], alpha);
        }
    } else {
        for (uint32_t i = 0; i < npix; i++) {
            uint32_t a = tex_data + i * 2u;
            uint16_t px = (uint16_t)(host_read8(ctx, a) | ((uint16_t)host_read8(ctx, a + 1u) << 8));
            uint8_t alpha = (colorkey && px == 0) ? 0u : 255u;
            rgba[i] = gles_rgb565_to_rgba8888(px, alpha);
        }
    }

    glBindTexture(GL_TEXTURE_2D, e->gl_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)tw, (GLsizei)th, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);

    if (gles_eye_tex == e->gl_tex) gles_eye_tex = 0;
    if (gles_wm_sign_bt_tex == e->gl_tex) gles_wm_sign_bt_tex = 0;
    if (gles_wm_sign_bbv_tex == e->gl_tex) gles_wm_sign_bbv_tex = 0;
    if (!is_8bit && tw == 128u && th == 128u) {
        uint16_t p00 = (uint16_t)(host_read8(ctx, tex_data) | ((uint16_t)host_read8(ctx, tex_data + 1u) << 8));
        uint32_t a_pup = tex_data + (16u * 128u + 80u) * 2u;
        uint16_t ppup = (uint16_t)(host_read8(ctx, a_pup) | ((uint16_t)host_read8(ctx, a_pup + 1u) << 8));
        uint32_t a_eye = tex_data + (79u * 128u + 32u) * 2u;
        uint16_t peye = (uint16_t)(host_read8(ctx, a_eye) | ((uint16_t)host_read8(ctx, a_eye + 1u) << 8));
        uint32_t a_emp = tex_data + (111u * 128u + 80u) * 2u;
        uint16_t pemp = (uint16_t)(host_read8(ctx, a_emp) | ((uint16_t)host_read8(ctx, a_emp + 1u) << 8));
        if (p00 == 0x0000u && ppup == 0x0020u && peye == 0xFFFFu && pemp == 0x0000u) {
            gles_eye_tex = e->gl_tex;
        }
    }
    if (!is_8bit && tw == 128u && th == 64u) {
        uint32_t a0 = tex_data + (32u * 128u + 64u) * 2u;
        uint32_t a1 = tex_data + (32u * 128u + 48u) * 2u;
        uint32_t a2 = tex_data + (32u * 128u + 80u) * 2u;
        uint32_t a3 = tex_data + (16u * 128u + 64u) * 2u;
        uint16_t s0 = (uint16_t)(host_read8(ctx, a0) | ((uint16_t)host_read8(ctx, a0 + 1u) << 8));
        uint16_t s1 = (uint16_t)(host_read8(ctx, a1) | ((uint16_t)host_read8(ctx, a1 + 1u) << 8));
        uint16_t s2 = (uint16_t)(host_read8(ctx, a2) | ((uint16_t)host_read8(ctx, a2 + 1u) << 8));
        uint16_t s3 = (uint16_t)(host_read8(ctx, a3) | ((uint16_t)host_read8(ctx, a3 + 1u) << 8));
        int is_bt  = (s0 == 0xF6DBu && s1 == 0xD843u && s2 == 0xCB4Du && s3 == 0xE630u);
        int is_bbv = (s0 == 0xD56Du && s1 == 0xAA87u && s2 == 0xD54Du && s3 == 0xE905u);
        if (is_bt || is_bbv) {
            if (is_bt)  gles_wm_sign_bt_tex  = e->gl_tex;
            if (is_bbv) gles_wm_sign_bbv_tex = e->gl_tex;
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            want_lin = 0;
        }
    }

    e->tex_data = tex_data;
    e->palette = palette;
    e->tw = tw;
    e->th = th;
    e->is_8bit = (uint8_t)is_8bit;
    e->colorkey = (uint8_t)colorkey;
    e->filter_lin = want_lin;
    e->hash = hash;
    gles_tex_cache_frame[slot] = gles_tex_hash_frame;
    e->last_use = gles_tex_tick;
    return e->gl_tex;
}

/* Draw a fullscreen 2D textured quad into the currently bound framebuffer. */
static void gles_draw_quad_2d_tint_ex(GLuint tex, int flip_y, int blend, float tint, float sx, float sy, float oy);
static void gles_draw_quad_2d_tint(GLuint tex, int flip_y, int blend, float tint) {
    gles_draw_quad_2d_tint_ex(tex, flip_y, blend, tint, 1.0f, 1.0f, 0.0f);
}
static void gles_draw_quad_2d_tint_ex(GLuint tex, int flip_y, int blend, float tint, float sx, float sy, float oy) {
    glUseProgram(gles_prog_2d);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    if (blend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(gles_2d_u_tex, 0);
    glUniform1i(gles_2d_u_use_tex, 1);
    glUniform3f(gles_2d_u_tint, 0.0f, 0.0f, 0.0f);

    float v0 = flip_y ? 0.0f : 1.0f;
    float v1 = flip_y ? 1.0f : 0.0f;
    float qx0 = -sx, qx1 = sx, qy0 = -sy + oy, qy1 = sy + oy;
    GlesVert q[6] = {
        { qx0, qy0, 0.0f, 1.0f, 0.0f, v0, tint, tint, tint, 1 },
        { qx1, qy0, 0.0f, 1.0f, 1.0f, v0, tint, tint, tint, 1 },
        { qx1, qy1, 0.0f, 1.0f, 1.0f, v1, tint, tint, tint, 1 },
        { qx0, qy0, 0.0f, 1.0f, 0.0f, v0, tint, tint, tint, 1 },
        { qx1, qy1, 0.0f, 1.0f, 1.0f, v1, tint, tint, tint, 1 },
        { qx0, qy1, 0.0f, 1.0f, 0.0f, v1, tint, tint, tint, 1 },
    };
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    GLuint vbo = gles_vbos[gles_vbo_idx];
    gles_vbo_idx = (gles_vbo_idx + 1) & (GLES_VBO_RING - 1);
    if (vbo) {
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(q), q, GL_STREAM_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), (const void *)offsetof(GlesVert, x));
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GlesVert), (const void *)offsetof(GlesVert, u));
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), (const void *)offsetof(GlesVert, r));
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    } else {
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].x);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].u);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].r);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }
}
static void gles_draw_quad_2d(GLuint tex, int flip_y, int blend) {
    gles_draw_quad_2d_tint(tex, flip_y, blend, 1.0f);
}

static void gles_begin_3d_if_needed(Context *ctx, uint32_t fb_addr, uint32_t lw, uint32_t lh) {
    if (!gles_ready) return;
    if (gles_sentinel_active && !gles_pending_clear) return;
    gles_frame_max_y = -2.0f;
    gles_tex_hash_frame++;

    gles_flush_batch();
    glBindFramebuffer(GL_FRAMEBUFFER, gles_fbo);
    glViewport(0, 0, (GLsizei)gles_fbo_w, (GLsizei)gles_fbo_h);
    glDepthMask(GL_TRUE);

    float cr = (float)((gles_clear_argb >> 16) & 0xFFu) / 255.0f;
    float cg = (float)((gles_clear_argb >> 8) & 0xFFu) / 255.0f;
    float cb = (float)(gles_clear_argb & 0xFFu) / 255.0f;
    glClearColor(cr, cg, cb, 1.0f);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | (gles_clear_z ? GL_DEPTH_BUFFER_BIT : 0));

    /* Check if any 2D background was already blitted to fb_addr before 3D started.
       Only scan once per frame; mid-frame clears already have GLES_SENTINEL set. */
    if (!gles_sentinel_active && fb_addr && lw > 0 && lh > 0 && lw * lh <= NGA_MAX_FB_PIX) {
        uint16_t clr565 = (uint16_t)(((gles_clear_argb >> 8) & 0xF800u) |
                                     ((gles_clear_argb >> 5) & 0x07E0u) |
                                     ((gles_clear_argb >> 3) & 0x001Fu));
        uint64_t clr64 = (uint64_t)clr565 | ((uint64_t)clr565 << 16) | ((uint64_t)clr565 << 32) | ((uint64_t)clr565 << 48);
        uint64_t sent64 = (uint64_t)GLES_SENTINEL | ((uint64_t)GLES_SENTINEL << 16) | ((uint64_t)GLES_SENTINEL << 32) | ((uint64_t)GLES_SENTINEL << 48);
        static uint32_t bg_rgba[NGA_MAX_FB_PIX];
        static uint16_t bg_prev16[NGA_MAX_FB_PIX];
        static uint32_t prev_bg_w = 0, prev_bg_h = 0;
        uint32_t npix = lw * lh;
        int any_bg = 0;
        int bg_dirty = (lw != prev_bg_w || lh != prev_bg_h);
        uint32_t i = 0;
#ifdef __vita__
        static uint32_t empty_size;
        static int need_upload;
        uint32_t result;
        bbv_bg_target=bg_rgba;
        bbv_bg_previous=bg_prev16;
        bbv_bg_clear=clr565;
        bbv_bg_was_empty=(empty_size==npix);
        if (bbv_parallel(fb_addr,npix,bg_rgba,&result)) {
            any_bg=(result & 255u)!=0;
            bg_dirty |= need_upload || (result>=256u);
            empty_size=any_bg ? 0 : npix;
            need_upload=!any_bg && bg_dirty;
            i=npix;
        } else {
            bg_dirty |= need_upload;
            empty_size=0;
            need_upload=1;
        }
        bbv_bg_target=NULL;
#endif
        while (i < npix) {
            uint32_t a = fb_addr + i * 2u;
            uint32_t off = a & (PAGE_SIZE - 1u);
            uint8_t *rp = read_pages[a >> PAGE_SHIFT];
            uint8_t *wp = write_pages[a >> PAGE_SHIFT];
            if (__builtin_expect(rp != NULL && wp != NULL && (off & 1u) == 0u, 1)) {
                uint32_t chunk = (PAGE_SIZE - off) >> 1;
                if (chunk > npix - i) chunk = npix - i;
                const uint16_t *src16 = (const uint16_t *)(rp + off);
                uint16_t *dst16 = (uint16_t *)(wp + off);
                uint32_t k = 0;
                if (!any_bg && (off & 7u) == 0u) {
                    k = gles_skip_empty(src16, chunk) & ~3u;
                    uint32_t n4 = chunk & ~3u;
                    for (; k < n4; k += 4u) {
                        uint64_t w64;
                        memcpy(&w64, src16 + k, 8);
                        if (w64 == sent64) continue;
                        if (w64 == clr64) {
                            memcpy(dst16 + k, &sent64, 8);
                            continue;
                        }
                        break;
                    }
                }
                for (; k < chunk; k++) {
                    uint16_t px = src16[k];
                    uint32_t idx = i + k;
                    if (px != clr565 && px != GLES_SENTINEL) {
                        if (!any_bg) {
                            if (bg_dirty) {
                                memset(bg_rgba, 0, (size_t)idx * sizeof(uint32_t));
                                memset(bg_prev16, 0, (size_t)idx * sizeof(uint16_t));
                            }
                            any_bg = 1;
                        }
                        if (bg_prev16[idx] != px) {
                            bg_prev16[idx] = px;
                            bg_rgba[idx] = gles_rgb565_to_rgba8888(px, 255);
                            bg_dirty = 1;
                        }
                    } else if (any_bg) {
                        if (bg_prev16[idx] != GLES_SENTINEL) {
                            bg_prev16[idx] = GLES_SENTINEL;
                            bg_rgba[idx] = 0;
                            bg_dirty = 1;
                        }
                    }
                    if (px != GLES_SENTINEL) dst16[k] = GLES_SENTINEL;
                }
                i += chunk;
            } else {
                uint16_t px = (uint16_t)(host_read8(ctx, a) | ((uint16_t)host_read8(ctx, a + 1u) << 8));
                if (px != clr565 && px != GLES_SENTINEL) {
                    if (!any_bg) {
                        if (bg_dirty) {
                            memset(bg_rgba, 0, (size_t)i * sizeof(uint32_t));
                            memset(bg_prev16, 0, (size_t)i * sizeof(uint16_t));
                        }
                        any_bg = 1;
                    }
                    if (bg_prev16[i] != px) {
                        bg_prev16[i] = px;
                        bg_rgba[i] = gles_rgb565_to_rgba8888(px, 255);
                        bg_dirty = 1;
                    }
                } else if (any_bg) {
                    if (bg_prev16[i] != GLES_SENTINEL) {
                        bg_prev16[i] = GLES_SENTINEL;
                        bg_rgba[i] = 0;
                        bg_dirty = 1;
                    }
                }
                if (px != GLES_SENTINEL) {
                    host_write8(ctx, a, (uint8_t)(GLES_SENTINEL & 0xFFu));
                    host_write8(ctx, a + 1u, (uint8_t)(GLES_SENTINEL >> 8));
                }
                i++;
            }
        }
        gles_sentinel_active = 1;
        if (any_bg) {
#ifdef __vita__
            static GLuint bg_tex = 0;
            if (!bg_tex) {
                glGenTextures(1, &bg_tex);
                glBindTexture(GL_TEXTURE_2D, bg_tex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            } else {
                glBindTexture(GL_TEXTURE_2D, bg_tex);
            }
            if (lw != prev_bg_w || lh != prev_bg_h) {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)lw, (GLsizei)lh, 0, GL_RGBA, GL_UNSIGNED_BYTE, bg_rgba);
                prev_bg_w = lw;
                prev_bg_h = lh;
            } else if (bg_dirty) {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)lw, (GLsizei)lh, GL_RGBA, GL_UNSIGNED_BYTE, bg_rgba);
            }
            if (gles_bg_zoom_cover == 1) {
                float z, crop;
                gles_bg_zoom_params(&z, &crop);
                gles_draw_quad_2d_tint_ex(bg_tex, 0, 1, 1.0f, gles_bg_sx_for(z, lw), z, (z - 1.0f) * (2.0f * crop - 1.0f));
            } else {
                gles_draw_quad_2d(bg_tex, 0, 1);
            }
#else
            gles_recreate_2d_tex(lw, lh);
            glBindTexture(GL_TEXTURE_2D, gles_tex_2d);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)lw, (GLsizei)lh, GL_RGBA, GL_UNSIGNED_BYTE, bg_rgba);
            if (gles_bg_zoom_cover == 1) {
                /* Zoom ONLY this backdrop quad (into the FBO, before 3D);
                   the 3D scene and HUD keep their normal scale. Y uses the
                   uniform zoom; X stretches further to close the side gaps. */
                float z, crop;
                gles_bg_zoom_params(&z, &crop);
                gles_draw_quad_2d_tint_ex(gles_tex_2d, 0, 1, 1.0f, gles_bg_sx_for(z, lw), z, (z - 1.0f) * (2.0f * crop - 1.0f));
            } else {
                gles_draw_quad_2d(gles_tex_2d, 0, 1);
            }
#endif
        }
    }
    gles_pending_clear = 0;
    gles_state.valid = 0;
    /* Pre-3D 2D sprites (e.g. World Map sky backdrop) are already composited into
       gles_fbo via bg_rgba above; only keep post-3D HUD/UI sprites for overlay. */
    gles_2d_sprite_count = 0;
}

static void gles_submit_nr_tris_inner(Context *ctx, uint32_t fb_addr, uint32_t fb_w, uint32_t fb_h);
static void gles_submit_nr_tris(Context *ctx, uint32_t fb_addr, uint32_t fb_w, uint32_t fb_h) {
    gles_submit_nr_tris_inner(ctx, fb_addr, fb_w, fb_h);
}
static void gles_submit_nr_tris_inner(Context *ctx, uint32_t fb_addr, uint32_t fb_w, uint32_t fb_h) {
    uint32_t nr = ctx->r[0];
    uint32_t tris = ctx->r[1];
    uint32_t count = ctx->r[2];
    if (!nr || !tris || count == 0) return;

    /* Maintain NRenderer16 triangle counter at [nr + 100]. */
    guest_write32(nr + 100u, guest_read32(nr + 100u) + count);
    gles_begin_3d_if_needed(ctx, fb_addr, fb_w, fb_h);

    uint32_t lw = guest_read32(nr + 0x04u);
    uint32_t lh = guest_read32(nr + 0x08u);
    if (lw == 0) lw = fb_w;
    if (lh == 0) lh = fb_h;

    uint32_t flags      = guest_read32(nr + 0x2Cu);
    uint32_t depth_func = guest_read32(nr + 0x30u);
    uint32_t flat_argb  = guest_read32(nr + 0x34u);
    uint32_t tex_env    = guest_read32(nr + 0x3Cu);
    uint32_t blend_src  = guest_read32(nr + 0x44u);
    uint32_t blend_dst  = guest_read32(nr + 0x48u);

    GLuint gl_tex = 0;
    if (flags & 0x10u) {
        int is_8bit = (guest_read32(nr + 0x14u) == 1u);
        uint32_t pal = guest_read32(nr + 0x18u);
        uint32_t tdata = guest_read32(nr + 0x1Cu);
        uint32_t tinfo = guest_read32(nr + 0x28u);
        uint32_t tw = 1u << (tinfo & 0x7Fu);
        uint32_t th = 1u << ((tinfo >> 8) & 0x7Fu);
        gl_tex = gles_get_texture(ctx, tdata, pal, tw, th, is_8bit, (flags & 0x20u) != 0);
    }

    /* Read live N3D perspective flag (n3d+0x80 bit 0x40) rather than relying on cached state. */
    int live_persp = gles_n3d_persp;
    if (gles_n3d_obj >= 0x20000000u && gles_n3d_obj < 0x30000000u) {
        live_persp = (guest_read32(gles_n3d_obj + 0x80u) & 0x40u) != 0;
    }

    /* Mask out non-batch-breaking bits (indirect vertex flag 0x800, dither 0x4000, smooth 0x2000, light bits handled per-vertex). */
    int has_tex  = (flags & 0x10u) != 0;
    int has_lit  = (flags & 0x1000u) != 0;
    uint32_t eff_tex_env = (has_lit && has_tex) ? tex_env : 0u;
    uint32_t state_flags = flags & (0x1u | 0x2u | 0x10u | 0x20u | 0x400u | 0x8000u);
    if (!gles_state.valid ||
        gles_state.tex != gl_tex ||
        gles_state.flags != state_flags ||
        gles_state.depth_func != depth_func ||
        gles_state.tex_env != eff_tex_env ||
        gles_state.blend_src != blend_src ||
        gles_state.blend_dst != blend_dst) {
        gles_flush_batch();
        gles_state.tex = gl_tex;
        gles_state.flags = state_flags;
        gles_state.depth_func = depth_func;
        gles_state.tex_env = eff_tex_env;
        gles_state.blend_src = blend_src;
        gles_state.blend_dst = blend_dst;
        gles_state.valid = 1;
    }

    float vp_scale = (float)(gles_active_vp_scale ? gles_active_vp_scale : 1u);
    float inv_w = 2.0f / ((float)lw * vp_scale);
    float inv_h = 2.0f / ((float)lh * vp_scale);
    float flat_r = (float)((flat_argb >> 16) & 0xFFu) / 255.0f;
    float flat_g = (float)((flat_argb >> 8) & 0xFFu) / 255.0f;
    float flat_b = (float)(flat_argb & 0xFFu) / 255.0f;

    int indirect = (flags & 0x800u) != 0;
    int rgb_lit  = (flags & 0x10000u) != 0;
    int smooth   = (flags & 0x2000u) != 0;
    int has_z    = (flags & 0x1u) != 0;
    uint32_t vstride = (has_tex && !has_lit) ? (has_z ? 12u : 8u) : 16u;

    float live_z_shift = 0.0f;
    if (gles_persp_fix && indirect && live_persp && has_z && gles_far_p > gles_near_p &&
        gles_n3d_obj >= 0x20000000u && gles_n3d_obj < 0x30000000u) {
        uint8_t raw_zb = host_read8(ctx, gles_n3d_obj + 0x86u);
        if (raw_zb != 0x7Fu) {
            int32_t zb = (int32_t)raw_zb - 0x7F;
            float z_shift = (float)zb * ((gles_far_p - gles_near_p) / 65535.0f) * 2.5f;
            if (zb < 0 && z_shift > -3.5f) z_shift = -3.5f;
            else if (zb > 0 && z_shift < 3.5f) z_shift = 3.5f;
            live_z_shift = z_shift;
        }
    }

    int gpu_view = bbv_gpu && gles_persp_fix && indirect && live_persp &&
        gles_vp_focal > 1.0f && has_z && gles_far_p > gles_near_p && gles_near_p > 0.0f &&
        !(gl_tex && (gl_tex == gles_wm_sign_bt_tex || gl_tex == gles_wm_sign_bbv_tex));
    if (gpu_view) {
        float scale = 1.0f / (gles_far_p - gles_near_p);
        float view[8] = { -gles_vp_focal * inv_w, gles_vp_focal * inv_h,
            gles_vp_cx * inv_w - 1.0f, 1.0f - gles_vp_cy * inv_h,
            (gles_far_p + gles_near_p) * scale, -2.0f * gles_far_p * gles_near_p * scale,
            gles_near_p, gles_far_p };
        if (memcmp(view, bbv_view, sizeof(view))) {
            gles_flush_batch();
            memcpy(bbv_view, view, sizeof(view));
        }
    }

    for (uint32_t t = 0; t < count; t++) {
        if (gles_vert_count + 3 > GLES_MAX_VERTS) gles_flush_batch();

        uint32_t va[3];
        if (indirect) {
            uint32_t base = tris + t * 12u;
            va[0] = guest_read32(base + 0u);
            va[1] = guest_read32(base + 4u);
            va[2] = guest_read32(base + 8u);
        } else {
            uint32_t base = tris + t * (vstride * 3u);
            va[0] = base + 0u;
            va[1] = base + vstride;
            va[2] = base + vstride * 2u;
        }
        if (!va[0] || !va[1] || !va[2]) continue;

        /* Ensure all 3 vertices of a triangle use a consistent projection path so
           we never mix w_clip = vz with w_clip = 1.0f within the same triangle. */
        int use_view_proj = 0;
        float tvx[3], tvy[3], tvz[3];
        if (gles_persp_fix && indirect && live_persp && gles_vp_focal > 1.0f) {
            use_view_proj = 1;
            float ox = gles_cam_err_valid ? gles_obj_err[0] : 0.0f;
            float oy = gles_cam_err_valid ? gles_obj_err[1] : 0.0f;
            float oz = gles_cam_err_valid ? gles_obj_err[2] : 0.0f;
            for (int k = 0; k < 3; k++) {
                tvx[k] = (float)(int32_t)guest_read32(va[k] + 0x14u) + ox;
                tvy[k] = (float)(int32_t)guest_read32(va[k] + 0x18u) + oy;
                tvz[k] = (float)(int32_t)guest_read32(va[k] + 0x1Cu) + oz;
                if (tvz[k] <= 1.0f) { use_view_proj = 0; break; }
            }
        }

        /* Smooth packed colour and texture coordinates are normalized in
           the vertex shader. Flat-shaded averages stay in the CPU path. */
        int raw_light = gpu_view && use_view_proj && has_lit && smooth && (rgb_lit || has_tex);
        uint32_t vc[3] = { 0, 0, 0 };
        float cr[3], cg[3], cb[3];
        if (has_lit) {
            vc[0] = guest_read32(va[0] + 12u);
            vc[1] = guest_read32(va[1] + 12u);
            vc[2] = guest_read32(va[2] + 12u);
            if (raw_light) {
                for (int k=0; k<3; k++) {
                    cg[k]=(float)((vc[k]>>8)&255u);
                    cr[k]=rgb_lit ? (float)((vc[k]>>16)&255u) : cg[k];
                    cb[k]=rgb_lit ? (float)(vc[k]&255u) : cg[k];
                }
            } else if (rgb_lit) {
                for (int k = 0; k < 3; k++) {
                    cr[k] = (float)((vc[k] >> 16) & 0xFFu) / 255.0f;
                    cg[k] = (float)((vc[k] >> 8) & 0xFFu) / 255.0f;
                    cb[k] = (float)(vc[k] & 0xFFu) / 255.0f;
                }
            } else {
                for (int k = 0; k < 3; k++) {
                    float lum = (float)((vc[k] >> 8) & 0xFFu) / 255.0f;
                    if (has_tex) {
                        cr[k] = cg[k] = cb[k] = lum;
                    } else if (tex_env == 1u) {
                        cr[k] = fminf(flat_r * lum * 2.0f, 1.0f);
                        cg[k] = fminf(flat_g * lum * 2.0f, 1.0f);
                        cb[k] = fminf(flat_b * lum * 2.0f, 1.0f);
                    } else if (tex_env == 2u) {
                        cr[k] = fminf(flat_r + lum, 1.0f);
                        cg[k] = fminf(flat_g + lum, 1.0f);
                        cb[k] = fminf(flat_b + lum, 1.0f);
                    } else {
                        cr[k] = flat_r * lum;
                        cg[k] = flat_g * lum;
                        cb[k] = flat_b * lum;
                    }
                }
            }
            if (!smooth) {
                float ar = (cr[0] + cr[1] + cr[2]) * (1.0f / 3.0f);
                float ag = (cg[0] + cg[1] + cg[2]) * (1.0f / 3.0f);
                float ab = (cb[0] + cb[1] + cb[2]) * (1.0f / 3.0f);
                cr[0] = cr[1] = cr[2] = ar;
                cg[0] = cg[1] = cg[2] = ag;
                cb[0] = cb[1] = cb[2] = ab;
            }
        } else if (has_tex) {
            cr[0] = cr[1] = cr[2] = 1.0f;
            cg[0] = cg[1] = cg[2] = 1.0f;
            cb[0] = cb[1] = cb[2] = 1.0f;
        } else {
            cr[0] = cr[1] = cr[2] = flat_r;
            cg[0] = cg[1] = cg[2] = flat_g;
            cb[0] = cb[1] = cb[2] = flat_b;
        }

        int is_bounce_pupil = 0;
        if (gl_tex && gl_tex == gles_eye_tex && has_tex) {
            int ok_u = 1, ok_v_lo = 1, ok_v_hi = 1;
            for (int k = 0; k < 3; k++) {
                uint32_t vuv = guest_read32(va[k] + 4u);
                float fu = (float)(int16_t)(vuv >> 16) * (1.0f / 4096.0f);
                float fv = (float)(int16_t)(vuv & 0xFFFFu) * (1.0f / 4096.0f);
                if (fu < 0.50f || fu > 0.76f) { ok_u = 0; break; }
                if (fv < 0.01f || fv > 0.26f) ok_v_lo = 0;
                if (fv < 0.74f || fv > 0.99f) ok_v_hi = 0;
            }
            if (ok_u && (ok_v_lo || ok_v_hi)) is_bounce_pupil = 1;
        }

        if (gpu_view && use_view_proj) {
            float bias = is_bounce_pupil && live_z_shift > -6.0f ? -6.0f : live_z_shift;
            for (int k = 0; k < 3; k++) {
                GlesVert *v = &gles_verts[gles_vert_count++];
                v->x = tvx[k]; v->y = tvy[k]; v->z = tvz[k] + bias; v->w = tvz[k];
                /* Only the death overlay tests this threshold. Avoid perspective division. */
                if (tvy[k] * bbv_view[1] >= (-0.72f - bbv_view[3]) * tvz[k])
                    gles_frame_max_y = 1.0f;
                uint32_t uv = has_tex ? guest_read32(va[k] + 4u) : 0;
                v->u = (float)(int16_t)(uv >> 16);
                v->v = (float)(int16_t)uv;
                v->r = cr[k]; v->g = cg[k]; v->b = cb[k];
                v->a = raw_light ? -1.0f : 0.0f; /* projection selector, fragment alpha comes from uAlpha */
            }
            ++gles_frame_tris;
            continue;
        }
        for (int k = 0; k < 3; k++) {
            uint32_t vxy = guest_read32(va[k] + 0u);
            int16_t sx = (int16_t)(vxy >> 16);
            int16_t sy = (int16_t)(vxy & 0xFFFFu);
            float sx_f = (float)sx;
            float sy_f = (float)sy;
            float z_ndc = 0.0f;
            float w_clip = 1.0f;
            if (has_z) {
                uint32_t vz_buf = guest_read32(va[k] + 8u) & 0xFFFFFFu;
                float d = (float)vz_buf / 16777215.0f;
                z_ndc = 2.0f * d - 1.0f;
            }
            if (use_view_proj) {
                /* Indirect N3D vertices carry exact 32-bit view-space (vx, vy, vz)
                   at offsets +0x14/+0x18/+0x1C (both unclipped and clipped).
                   Projecting directly in IEEE-754 float with sub-unit matrix error
                   compensation gives exact perspective-correct UVs (w_clip = vz)
                   and infinite subpixel precision without int16 clamping or CPU
                   triangle subdivision. */
                float vx = tvx[k], vy = tvy[k], vz = tvz[k];
                float inv_vz = 1.0f / vz;
                sx_f = gles_vp_cx - (gles_vp_focal * vx) * inv_vz;
                sy_f = gles_vp_cy - (gles_vp_focal * vy) * inv_vz;
                w_clip = vz;
                if (has_z && gles_far_p > gles_near_p) {
                    float z_eff = vz + live_z_shift;
                    if (1) {
                        if (1) {
                        }
                    }
                    if (is_bounce_pupil) {
                        /* Ensure Bounce's black pupil quad always wins depth over the white
                           eyeball even at grazing side angles when looking left-right. */
                        float pupil_max_z = vz - 6.0f;
                        if (z_eff > pupil_max_z) z_eff = pupil_max_z;
                    }
                    if (z_eff < gles_near_p) z_eff = gles_near_p;
                    if (z_eff > gles_far_p) z_eff = gles_far_p;
                    float inv_range = 1.0f / (gles_far_p - gles_near_p);
                    float A = (gles_far_p + gles_near_p) * inv_range;
                    float B = (-2.0f * gles_far_p * gles_near_p) * inv_range;
                    z_ndc = (A * z_eff + B) / z_eff;
                }
            } else if (has_z && gles_persp_fix) {
                uint32_t vz_buf = guest_read32(va[k] + 8u) & 0xFFFFFFu;
                /* Subtract the +0x7F bias baked into NRenderer16's 16-bit z_buf
                   so near-clipped / fallback triangles (e.g. large river/ground
                   quads) match the exact depth space of use_view_proj==1 instead
                   of shifting ~51 world units further back, and keep live_persp==0
                   meshes in the same hyperbolic depth buffer space. */
                int32_t z16 = (int32_t)(vz_buf >> 8) - 0x7F;
                if (z16 < 0) z16 = 0;
                float d = (float)z16 / 65535.0f;
                float z_eff = gles_near_p + d * (gles_far_p - gles_near_p);
                if (z_eff < 1.0f) z_eff = 1.0f;
                if (live_persp) w_clip = z_eff;
                if (gles_far_p > gles_near_p) {
                    float inv_range = 1.0f / (gles_far_p - gles_near_p);
                    float A = (gles_far_p + gles_near_p) * inv_range;
                    float B = (-2.0f * gles_far_p * gles_near_p) * inv_range;
                    z_ndc = (A * z_eff + B) / z_eff;
                }
            }
            if (gl_tex && (gl_tex == gles_wm_sign_bt_tex || gl_tex == gles_wm_sign_bbv_tex)) {
                /* Gentle continuous floating bob on the world map fork signposts. */
                float t_sec = (float)SDL_GetTicks() * 0.001f;
                float phase = (gl_tex == gles_wm_sign_bt_tex) ? 0.0f : 1.7f;
                sy_f += sinf(t_sec * 3.0f + phase) * 4.5f;
            }
            float fu = 0.0f, fv = 0.0f;
            if (has_tex) {
                uint32_t vuv = guest_read32(va[k] + 4u);
                fu = (float)(int16_t)(vuv >> 16) * (1.0f / 4096.0f);
                fv = (float)(int16_t)(vuv & 0xFFFFu) * (1.0f / 4096.0f);
            }
            GlesVert *gv = &gles_verts[gles_vert_count++];
            gv->x = sx_f * inv_w - 1.0f;
            gv->y = 1.0f - sy_f * inv_h;
            if (gv->y > gles_frame_max_y) gles_frame_max_y = gv->y;
            gv->z = z_ndc;
            gv->w = w_clip;
            gv->u = fu;
            gv->v = fv;
            gv->r = cr[k];
            gv->g = cg[k];
            gv->b = cb[k];
            gv->a = 1.0f;
        }
        gles_frame_tris++;
    }
}

/* Colored-rect batcher for the GLES2 Tab Settings overlay. */
#define GLES_UI_MAX_VERTS 32768
static GlesVert gles_ui_verts[GLES_UI_MAX_VERTS];
static int gles_ui_count;
static int gles_ui_w = 480, gles_ui_h = 640;

static void gles_ui_begin(int win_w, int win_h) {
    gles_ui_w = win_w > 0 ? win_w : 480;
    gles_ui_h = win_h > 0 ? win_h : 640;
    gles_ui_count = 0;
}

static void gles_ui_rect(float x, float y, float w, float h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (gles_ui_count + 6 > GLES_UI_MAX_VERTS) return;
    float x0 = (2.0f * x / (float)gles_ui_w) - 1.0f;
    float y0 = 1.0f - (2.0f * y / (float)gles_ui_h);
    float x1 = (2.0f * (x + w) / (float)gles_ui_w) - 1.0f;
    float y1 = 1.0f - (2.0f * (y + h) / (float)gles_ui_h);
    float fr = r / 255.0f, fg = g / 255.0f, fb = b / 255.0f, fa = a / 255.0f;
    GlesVert v[6] = {
        { x0, y1, 0, 1, 0, 0, fr, fg, fb, fa },
        { x1, y1, 0, 1, 0, 0, fr, fg, fb, fa },
        { x1, y0, 0, 1, 0, 0, fr, fg, fb, fa },
        { x0, y1, 0, 1, 0, 0, fr, fg, fb, fa },
        { x1, y0, 0, 1, 0, 0, fr, fg, fb, fa },
        { x0, y0, 0, 1, 0, 0, fr, fg, fb, fa },
    };
    memcpy(&gles_ui_verts[gles_ui_count], v, sizeof(v));
    gles_ui_count += 6;
}

static void gles_ui_flush(void) {
    if (gles_ui_count == 0) return;
    glUseProgram(gles_prog_2d);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUniform1i(gles_2d_u_use_tex, 0);
    glUniform3f(gles_2d_u_tint, 0.0f, 0.0f, 0.0f);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &gles_ui_verts[0].x);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &gles_ui_verts[0].u);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &gles_ui_verts[0].r);
    glDrawArrays(GL_TRIANGLES, 0, gles_ui_count);
    gles_ui_count = 0;
}

#ifdef __ANDROID__
/* Procedural anti-aliased SDF icon atlas (512x256 = 8 cells of 128x128) for sleek
   white/transparent/black Android virtual controls (analog rings, knobs, jump arrow,
   form swap arrows, pause bars, gyro crosshair, edge chevrons). */
static GLuint gles_touch_icon_tex = 0;

static float gles_sd_seg(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax, pay = py - ay, bax = bx - ax, bay = by - ay;
    float h = (pax * bax + pay * bay) / (bax * bax + bay * bay + 1e-6f);
    if (h < 0.0f) h = 0.0f;
    if (h > 1.0f) h = 1.0f;
    float dx = pax - bax * h, dy = pay - bay * h;
    return sqrtf(dx * dx + dy * dy);
}

static float gles_smooth_edge(float d, float w) {
    float t = (w - d) / (2.0f * w);
    if (t < 0.0f) return 0.0f;
    if (t > 1.0f) return 1.0f;
    return t * t * (3.0f - 2.0f * t);
}

static void gles_blend_px(uint8_t *dst, float r, float g, float b, float a) {
    if (a <= 0.001f) return;
    float da = dst[3] / 255.0f;
    float oa = a + da * (1.0f - a);
    if (oa <= 0.001f) return;
    float dr = dst[0] / 255.0f, dg = dst[1] / 255.0f, db = dst[2] / 255.0f;
    float or_ = (r * a + dr * da * (1.0f - a)) / oa;
    float og  = (g * a + dg * da * (1.0f - a)) / oa;
    float ob  = (b * a + db * da * (1.0f - a)) / oa;
    dst[0] = (uint8_t)(or_ * 255.0f + 0.5f);
    dst[1] = (uint8_t)(og  * 255.0f + 0.5f);
    dst[2] = (uint8_t)(ob  * 255.0f + 0.5f);
    dst[3] = (uint8_t)(oa  * 255.0f + 0.5f);
}

static void gles_ensure_touch_icons(void) {
    if (gles_touch_icon_tex) return;
    const int CW = 128, CH = 128, AW = 512, AH = 256;
    uint8_t *rgba = (uint8_t *)calloc((size_t)AW * (size_t)AH * 4u, 1);
    if (!rgba) return;
    const float aa = 0.018f;

    for (int cell = 0; cell < 8; cell++) {
        int ox = (cell % 4) * CW, oy = (cell / 4) * CH;
        for (int py = 0; py < CH; py++) {
            float y = ((float)py + 0.5f) / (float)CH * 2.0f - 1.0f; /* -1 top .. +1 bottom */
            for (int px = 0; px < CW; px++) {
                float x = ((float)px + 0.5f) / (float)CW * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                uint8_t *dst = &rgba[((oy + py) * AW + (ox + px)) * 4];

                if (cell == 0) {
                    /* Analog Base Ring: dark glass interior + sleek white outer ring + 4 subtle dir dots */
                    float fill = gles_smooth_edge(r - 0.88f, aa);
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, fill * 0.24f);
                    float rim_blk = gles_smooth_edge(fabsf(r - 0.88f) - 0.055f, aa);
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, rim_blk * 0.40f);
                    float rim_wht = gles_smooth_edge(fabsf(r - 0.88f) - 0.028f, aa);
                    gles_blend_px(dst, 1.0f, 1.0f, 1.0f, rim_wht * 0.78f);
                    /* 4 subtle directional pips (N/S/E/W) */
                    float ddot = fminf(fminf(sqrtf(x*x + (y+0.64f)*(y+0.64f)),
                                             sqrtf(x*x + (y-0.64f)*(y-0.64f))),
                                       fminf(sqrtf((x+0.64f)*(x+0.64f) + y*y),
                                             sqrtf((x-0.64f)*(x-0.64f) + y*y)));
                    float pip = gles_smooth_edge(ddot - 0.045f, aa);
                    gles_blend_px(dst, 1.0f, 1.0f, 1.0f, pip * 0.45f);
                } else if (cell == 1) {
                    /* Analog Thumb Knob: soft drop shadow + frosted white circle + subtle inner ring */
                    float sh = gles_smooth_edge(r - 0.86f, 0.08f);
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, sh * 0.42f);
                    float body = gles_smooth_edge(r - 0.76f, aa);
                    gles_blend_px(dst, 1.0f, 1.0f, 1.0f, body * 0.78f);
                    float inner = gles_smooth_edge(fabsf(r - 0.56f) - 0.025f, aa);
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, inner * 0.16f);
                } else if (cell == 2) {
                    /* Horizontal Rotate Track Pill with < > chevrons */
                    float dpill = gles_sd_seg(x, y, -0.45f, 0.0f, 0.45f, 0.0f) - 0.44f;
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, gles_smooth_edge(dpill, aa) * 0.28f);
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, gles_smooth_edge(fabsf(dpill) - 0.045f, aa) * 0.35f);
                    gles_blend_px(dst, 1.0f, 1.0f, 1.0f, gles_smooth_edge(fabsf(dpill) - 0.022f, aa) * 0.75f);
                    float dl = fminf(gles_sd_seg(x, y, -0.52f, -0.17f, -0.68f, 0.0f),
                                     gles_sd_seg(x, y, -0.68f,  0.0f, -0.52f, 0.17f));
                    float dr = fminf(gles_sd_seg(x, y,  0.52f, -0.17f,  0.68f, 0.0f),
                                     gles_sd_seg(x, y,  0.68f,  0.0f,  0.52f, 0.17f));
                    float chev = fminf(dl, dr);
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, gles_smooth_edge(chev - 0.065f, aa) * 0.40f);
                    gles_blend_px(dst, 1.0f, 1.0f, 1.0f, gles_smooth_edge(chev - 0.036f, aa) * 0.85f);
                } else if (cell == 3 || cell == 4 || cell == 5 || cell == 6) {
                    /* Circular Glass Button Base (shared by Jump, Form, Pause, Recenter) */
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, gles_smooth_edge(r - 0.86f, aa) * 0.30f);
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, gles_smooth_edge(fabsf(r - 0.86f) - 0.055f, aa) * 0.42f);
                    gles_blend_px(dst, 1.0f, 1.0f, 1.0f, gles_smooth_edge(fabsf(r - 0.86f) - 0.028f, aa) * 0.82f);
                    float dsym = 10.0f;
                    if (cell == 3) {
                        /* JUMP: sleek upward double chevron / arrow */
                        float c1 = fminf(gles_sd_seg(x, y, -0.34f,  0.04f, 0.0f, -0.32f),
                                         gles_sd_seg(x, y,  0.0f,  -0.32f, 0.34f, 0.04f));
                        float c2 = fminf(gles_sd_seg(x, y, -0.26f,  0.34f, 0.0f,  0.06f),
                                         gles_sd_seg(x, y,  0.0f,   0.06f, 0.26f, 0.34f));
                        dsym = fminf(c1, c2);
                    } else if (cell == 4) {
                        /* FORM: circular morph/swap arrows (ring with gaps + arrowheads) */
                        float ang = atan2f(y, x);
                        float darc = fabsf(r - 0.40f);
                        int in_gap = (fabsf(ang) < 0.38f || fabsf(fabsf(ang) - 3.14159f) < 0.38f);
                        if (!in_gap) dsym = fminf(dsym, darc);
                        /* Top-right arrowhead & bottom-left arrowhead */
                        dsym = fminf(dsym, gles_sd_seg(x, y,  0.37f, -0.14f,  0.22f, -0.24f));
                        dsym = fminf(dsym, gles_sd_seg(x, y,  0.37f, -0.14f,  0.46f, -0.30f));
                        dsym = fminf(dsym, gles_sd_seg(x, y, -0.37f,  0.14f, -0.22f,  0.24f));
                        dsym = fminf(dsym, gles_sd_seg(x, y, -0.37f,  0.14f, -0.46f,  0.30f));
                    } else if (cell == 5) {
                        /* PAUSE: two crisp vertical rounded bars */
                        dsym = fminf(gles_sd_seg(x, y, -0.22f, -0.32f, -0.22f, 0.32f),
                                     gles_sd_seg(x, y,  0.22f, -0.32f,  0.22f, 0.32f));
                    } else if (cell == 6) {
                        /* GYRO RECENTER: crisp crosshair + center dot */
                        dsym = fminf(fabsf(r - 0.38f), r - 0.06f);
                        dsym = fminf(dsym, gles_sd_seg(x, y, -0.56f, 0.0f, -0.22f, 0.0f));
                        dsym = fminf(dsym, gles_sd_seg(x, y,  0.22f, 0.0f,  0.56f, 0.0f));
                        dsym = fminf(dsym, gles_sd_seg(x, y,  0.0f, -0.56f, 0.0f, -0.22f));
                        dsym = fminf(dsym, gles_sd_seg(x, y,  0.0f,  0.22f, 0.0f,  0.56f));
                    }
                    float sw = (cell == 5) ? 0.085f : 0.055f;
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, gles_smooth_edge(dsym - (sw + 0.035f), aa) * 0.45f);
                    gles_blend_px(dst, 1.0f, 1.0f, 1.0f, gles_smooth_edge(dsym - sw, aa) * 0.92f);
                } else if (cell == 7) {
                    /* Sleek standalone left chevron '<' for subtle edge rotate hints */
                    float dc = fminf(gles_sd_seg(x, y, 0.24f, -0.46f, -0.26f, 0.0f),
                                     gles_sd_seg(x, y, -0.26f, 0.0f,   0.24f, 0.46f));
                    gles_blend_px(dst, 0.0f, 0.0f, 0.0f, gles_smooth_edge(dc - 0.11f, aa) * 0.42f);
                    gles_blend_px(dst, 1.0f, 1.0f, 1.0f, gles_smooth_edge(dc - 0.065f, aa) * 0.85f);
                }
            }
        }
    }

    glGenTextures(1, &gles_touch_icon_tex);
    glBindTexture(GL_TEXTURE_2D, gles_touch_icon_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, AW, AH, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    free(rgba);
}

static void gles_ui_draw_icon(int cell, float x, float y, float w, float h, float alpha, int flip_x) {
    if (!gles_ready || cell < 0 || cell > 7) return;
    gles_ensure_touch_icons();
    if (!gles_touch_icon_tex) return;

    float x0 = (2.0f * x / (float)gles_ui_w) - 1.0f;
    float y0 = 1.0f - (2.0f * y / (float)gles_ui_h);
    float x1 = (2.0f * (x + w) / (float)gles_ui_w) - 1.0f;
    float y1 = 1.0f - (2.0f * (y + h) / (float)gles_ui_h);
    float u0 = ((float)(cell % 4) + 0.005f) * 0.25f;
    float u1 = ((float)(cell % 4) + 0.995f) * 0.25f;
    float v0 = ((float)(cell / 4) + 0.005f) * 0.50f;
    float v1 = ((float)(cell / 4) + 0.995f) * 0.50f;
    if (flip_x) { float t = u0; u0 = u1; u1 = t; }

    glUseProgram(gles_prog_2d);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gles_touch_icon_tex);
    glUniform1i(gles_2d_u_tex, 0);
    glUniform1i(gles_2d_u_use_tex, 1);
    glUniform3f(gles_2d_u_tint, 0.0f, 0.0f, 0.0f);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    GlesVert q[6] = {
        { x0, y1, 0, 1, u0, v1, 1, 1, 1, alpha },
        { x1, y1, 0, 1, u1, v1, 1, 1, 1, alpha },
        { x1, y0, 0, 1, u1, v0, 1, 1, 1, alpha },
        { x0, y1, 0, 1, u0, v1, 1, 1, 1, alpha },
        { x1, y0, 0, 1, u1, v0, 1, 1, 1, alpha },
        { x0, y0, 0, 1, u0, v0, 1, 1, 1, alpha },
    };
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].x);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].u);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].r);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

static GLuint gles_ctrl_tex[7];
static int gles_ctrl_tex_tried;

static void gles_ensure_ctrl_icons(void) {
    if (gles_ctrl_tex_tried || !gles_ready) return;
    gles_ctrl_tex_tried = 1;
    static const char *names[7] = {
        "ctrl_icons/ctrl_mode_0.bin",
        "ctrl_icons/ctrl_mode_1.bin",
        "ctrl_icons/ctrl_mode_2.bin",
        "ctrl_icons/guide_0.bin",
        "ctrl_icons/guide_1.bin",
        "ctrl_icons/guide_2.bin",
        "ctrl_icons/guide_3.bin",
    };
    for (int idx = 0; idx < 7; idx++) {
        FILE *fp = fopen(names[idx], "rb");
        if (!fp) continue;
        uint16_t wh[2] = {0, 0};
        uint8_t pal[1024];
        if (fread(wh, 2, 2, fp) == 2 && wh[0] > 0 && wh[0] <= 512 && wh[1] > 0 && wh[1] <= 512 &&
            fread(pal, 1, 1024, fp) == 1024) {
            size_t npix = (size_t)wh[0] * (size_t)wh[1];
            uint8_t *idxs = (uint8_t *)malloc(npix);
            uint8_t *rgba = (uint8_t *)malloc(npix * 4u);
            if (idxs && rgba && fread(idxs, 1, npix, fp) == npix) {
                for (size_t i = 0; i < npix; i++) {
                    const uint8_t *c = &pal[(size_t)idxs[i] * 4u];
                    rgba[i * 4u + 0] = c[0];
                    rgba[i * 4u + 1] = c[1];
                    rgba[i * 4u + 2] = c[2];
                    rgba[i * 4u + 3] = c[3];
                }
                glGenTextures(1, &gles_ctrl_tex[idx]);
                glBindTexture(GL_TEXTURE_2D, gles_ctrl_tex[idx]);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)wh[0], (GLsizei)wh[1], 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
            }
            free(idxs);
            free(rgba);
        }
        fclose(fp);
    }
}

static void gles_ui_draw_ctrl_icon(int idx, float x, float y, float w, float h, float alpha) {
    if (!gles_ready || idx < 0 || idx > 6) return;
    gles_ensure_ctrl_icons();
    if (!gles_ctrl_tex[idx]) return;
    float x0 = (2.0f * x / (float)gles_ui_w) - 1.0f;
    float y0 = 1.0f - (2.0f * y / (float)gles_ui_h);
    float x1 = (2.0f * (x + w) / (float)gles_ui_w) - 1.0f;
    float y1 = 1.0f - (2.0f * (y + h) / (float)gles_ui_h);
    glUseProgram(gles_prog_2d);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gles_ctrl_tex[idx]);
    glUniform1i(gles_2d_u_tex, 0);
    glUniform1i(gles_2d_u_use_tex, 1);
    glUniform3f(gles_2d_u_tint, 0.0f, 0.0f, 0.0f);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    GlesVert q[6] = {
        { x0, y1, 0, 1, 0.0f, 1.0f, 1, 1, 1, alpha },
        { x1, y1, 0, 1, 1.0f, 1.0f, 1, 1, 1, alpha },
        { x1, y0, 0, 1, 1.0f, 0.0f, 1, 1, 1, alpha },
        { x0, y1, 0, 1, 0.0f, 1.0f, 1, 1, 1, alpha },
        { x1, y0, 0, 1, 1.0f, 0.0f, 1, 1, 1, alpha },
        { x0, y0, 0, 1, 0.0f, 0.0f, 1, 1, 1, alpha },
    };
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].x);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].u);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].r);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}
#endif

static GLuint gles_get_2d_texture(Context *ctx, uint32_t pixels, uint32_t w, uint32_t h) {
    if (!pixels || w == 0 || h == 0 || w > 1024 || h > 1024) return 0;
    gles_2d_tex_tick++;

    /* Fast FNV-1a sample hash of ARGB4444 pixels */
    uint32_t hash = 2166136261u;
    uint32_t nbytes = w * h * 2u;
    uint32_t step = nbytes > 128u ? (nbytes / 128u) : 1u;
    for (uint32_t i = 0; i < nbytes; i += step) {
        hash ^= host_read8(ctx, pixels + i);
        hash *= 16777619u;
    }

    uint8_t want_lin = gles_tex_linear ? 1u : 0u;
    int free_idx = -1, lru_idx = 0;
    uint32_t lru_tick = 0xFFFFFFFFu;
    for (int i = 0; i < GLES_2D_TEX_CACHE; i++) {
        Gles2DTexEntry *e = &gles_2d_tex_cache[i];
        if (e->gl_tex) {
            if (e->pixels == pixels && e->w == w && e->h == h && e->hash == hash) {
                e->last_use = gles_2d_tex_tick;
                if (e->filter_lin != want_lin &&
                    e->gl_tex != gles_wm_sign_bt_tex && e->gl_tex != gles_wm_sign_bbv_tex) {
                    glBindTexture(GL_TEXTURE_2D, e->gl_tex);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
                    e->filter_lin = want_lin;
                }
                return e->gl_tex;
            }
            if (e->last_use < lru_tick) { lru_tick = e->last_use; lru_idx = i; }
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }

    int slot = free_idx >= 0 ? free_idx : lru_idx;
    Gles2DTexEntry *e = &gles_2d_tex_cache[slot];
    if (!e->gl_tex) glGenTextures(1, &e->gl_tex);

    static uint32_t rgba4[1024 * 1024];
    uint32_t npix = w * h;
    for (uint32_t i = 0; i < npix; i++) {
        uint32_t a = pixels + i * 2u;
        uint16_t px = (uint16_t)(host_read8(ctx, a) | ((uint16_t)host_read8(ctx, a + 1u) << 8));
        uint32_t a4 = (px >> 12) & 0xFu;
        uint32_t r4 = (px >> 8) & 0xFu;
        uint32_t g4 = (px >> 4) & 0xFu;
        uint32_t b4 = px & 0xFu;
        rgba4[i] = (r4 * 17u) | ((g4 * 17u) << 8) | ((b4 * 17u) << 16) | ((a4 * 17u) << 24);
    }

    glBindTexture(GL_TEXTURE_2D, e->gl_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, want_lin ? GL_LINEAR : GL_NEAREST);

    e->pixels = pixels;
    e->w = w;
    e->h = h;
    e->hash = hash;
    e->last_use = gles_2d_tex_tick;
    e->filter_lin = want_lin;
    return e->gl_tex;
}

static void gles_submit_2d_sprite(Context *ctx, uint32_t fb_addr, uint32_t fb_w, uint32_t fb_h) {
    if (!gles_ready || !gles_enabled || !fb_addr) return;
    if (gles_2d_sprite_count >= GLES_MAX_2D_SPRITES) return;

    uint32_t sp = ctx->r[13];
    uint32_t dst_fb = guest_read32(sp + 0x7Cu);
    if (dst_fb != fb_addr) return;

    uint32_t dst_w = guest_read32(sp + 0x78u);
    uint32_t dst_h = fb_h;
    if (dst_w == 0) dst_w = fb_w;
    if (dst_h == 0) dst_h = 320u;

    uint32_t src_surf = ctx->r[4];
    if (src_surf < 0x10000000u || src_surf >= 0x30000000u) return;
    uint32_t src_w = guest_read32(src_surf + 0x0u);
    uint32_t src_h = guest_read32(src_surf + 0x4u);
    uint32_t src_px = guest_read32(src_surf + 0xCu);
    if (!src_px || src_w == 0 || src_w > 1024) return;

    int32_t sx = (int32_t)guest_read32(sp + 0xF0u);
    int32_t sy = (int32_t)guest_read32(sp + 0xF4u);
    int32_t sw = (int32_t)guest_read32(sp + 0xF8u);
    int32_t sh = (int32_t)guest_read32(sp + 0xFCu);
    if (sw <= 0 || sh <= 0) return;
    if (src_h < (uint32_t)(sy + sh)) src_h = (uint32_t)(sy + sh);
    if (src_h == 0 || src_h > 1024) return;

    int32_t dx0 = (int32_t)guest_read32(sp + 0x60u);
    int32_t dy0 = (int32_t)guest_read32(sp + 0x64u);
    int32_t dx1 = (int32_t)guest_read32(sp + 0x68u);
    int32_t dy1 = (int32_t)guest_read32(sp + 0x6Cu);
    int32_t cx0 = (int32_t)guest_read32(sp + 0x4Cu);
    int32_t cy0 = (int32_t)guest_read32(sp + 0x48u);
    int32_t cx1 = (int32_t)guest_read32(sp + 0x44u);
    int32_t cy1 = (int32_t)guest_read32(sp + 0x40u);
    if (cx1 <= cx0 || cy1 <= cy0 || dx1 <= dx0 || dy1 <= dy0) return;

    uint32_t blend_mode = guest_read32(sp + 0x100u);
    if (blend_mode > 1u) return;

    union { float f; uint32_t u; } af, taf;
    af.u = guest_read32(sp + 0x104u);
    taf.u = guest_read32(sp + 0x118u);
    uint32_t tint_rgb = guest_read32(sp + 0x11Cu);
    if (af.f <= 0.001f) return;
    if (af.f > 1.0f) af.f = 1.0f;
    if (taf.f < 0.0f) taf.f = 0.0f;
    if (taf.f > 1.0f) taf.f = 1.0f;

    if (getenv("NGA_BG_DEBUG")) {
        static int spr_log_left = 80;
        if (spr_log_left > 0) {
            spr_log_left--;
            fprintf(stderr, "BGSPR flag=%d dst=(%d,%d)-(%d,%d) dw=%u dh=%u src=(%d,%d %dx%d) srcwh=%ux%u a=%.2f ndcw=%.2f ndch=%.2f\n",
                    gles_bg_zoom_cover, cx0, cy0, cx1, cy1, dst_w, dst_h, sx, sy, sw, sh, src_w, src_h, af.f,
                    2.0f * (float)(cx1 - cx0) / (float)dst_w, 2.0f * (float)(cy1 - cy0) / (float)dst_h);
            fflush(stderr);
        }
    }

    GLuint gl_tex = gles_get_2d_texture(ctx, src_px, src_w, src_h);
    if (!gl_tex) return;

    float inv_dw = 1.0f / (float)(dx1 - dx0);
    float inv_dh = 1.0f / (float)(dy1 - dy0);
    float tx0 = (float)(cx0 - dx0) * inv_dw;
    float ty0 = (float)(cy0 - dy0) * inv_dh;
    float tx1 = (float)(cx1 - dx0) * inv_dw;
    float ty1 = (float)(cy1 - dy0) * inv_dh;

    Gles2DSprite *s = &gles_2d_sprites[gles_2d_sprite_count++];
    s->gl_tex = gl_tex;
    s->x0 = (2.0f * (float)cx0 / (float)dst_w) - 1.0f;
    s->y0 = 1.0f - (2.0f * (float)cy0 / (float)dst_h);
    s->x1 = (2.0f * (float)cx1 / (float)dst_w) - 1.0f;
    s->y1 = 1.0f - (2.0f * (float)cy1 / (float)dst_h);
    float su0 = (float)sx + tx0 * (float)sw;
    float sv0 = (float)sy + ty0 * (float)sh;
    float su1 = (float)sx + tx1 * (float)sw;
    float sv1 = (float)sy + ty1 * (float)sh;
    /* Half-texel UV inset for atlas sub-rectangles under GL_LINEAR filtering
       prevents neighboring glyphs/cells in font/UI atlases from bleeding into edges. */
    if (gles_tex_linear) {
        if (sw < (int32_t)src_w && (su1 - su0) > 1.0f) { su0 += 0.5f; su1 -= 0.5f; }
        if (sh < (int32_t)src_h && (sv1 - sv0) > 1.0f) { sv0 += 0.5f; sv1 -= 0.5f; }
    }
    s->u0 = su0 / (float)src_w;
    s->v0 = sv0 / (float)src_h;
    s->u1 = su1 / (float)src_w;
    s->v1 = sv1 / (float)src_h;
    s->alpha = af.f;
    s->tr = ((float)((tint_rgb >> 16) & 0xFFu) / 255.0f) * taf.f;
    s->tg = ((float)((tint_rgb >> 8) & 0xFFu) / 255.0f) * taf.f;
    s->tb = ((float)(tint_rgb & 0xFFu) / 255.0f) * taf.f;
    s->additive = (blend_mode == 1u);
}

static void gles_draw_2d_sprites(void) {
    if (gles_2d_sprite_count == 0) return;
    static GlesVert spr_verts[GLES_MAX_2D_SPRITES * 6];
    float bgz = 1.0f, bgcrop = 0.5f;
    if (gles_bg_zoom_cover) gles_bg_zoom_params(&bgz, &bgcrop);
    for (int i = 0; i < gles_2d_sprite_count; i++) {
        Gles2DSprite *s = &gles_2d_sprites[i];
        float x0 = s->x0, y0 = s->y0, x1 = s->x1, y1 = s->y1;
        /* Backdrop sprites (cover ~whole frame height; in a wide logical
           fb a portrait backdrop is only ~half the NDC width): zoom image
           only, biased toward the bottom; HUD/UI sprites keep scale.
           Note sprite NDC y0 is the TOP (+y) and y1 the bottom, so the
           height is (y0 - y1), positive. */
        if (gles_bg_zoom_cover == 1 && (y0 - y1) >= 1.8f) {
            float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
            float hw = (x1 - x0) * 0.5f * gles_bg_sx_for(bgz, nga_fb_w), hh = (y1 - y0) * 0.5f * bgz;
            float oy = (y0 - y1) * 0.5f * (bgz - 1.0f) * (2.0f * bgcrop - 1.0f);
            x0 = cx - hw; x1 = cx + hw; y0 = cy - hh + oy; y1 = cy + hh + oy;
        } else if (gles_bg_zoom_cover == 2 && (y0 - y1) >= 1.8f) {
            /* Level Complete / Game Over: 70% zoomed + 30% stretched to fill width. */
            float w_ndc = x1 - x0;
            if (w_ndc > 0.05f && w_ndc < 1.98f) {
                float sx_need = (2.0f / w_ndc) * 1.02f;
                float sy = 1.0f + 0.70f * (sx_need - 1.0f);
                float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
                float hw = w_ndc * 0.5f * sx_need;
                float hh = (y1 - y0) * 0.5f * sy; /* negative, matching y0 > y1 */
                x0 = cx - hw; x1 = cx + hw; y0 = cy - hh; y1 = cy + hh;
            }
        }
        GlesVert *q = &spr_verts[i * 6];
        q[0] = (GlesVert){ x0, y1, 0, 1, s->u0, s->v1, 1, 1, 1, s->alpha };
        q[1] = (GlesVert){ x1, y1, 0, 1, s->u1, s->v1, 1, 1, 1, s->alpha };
        q[2] = (GlesVert){ x1, y0, 0, 1, s->u1, s->v0, 1, 1, 1, s->alpha };
        q[3] = (GlesVert){ x0, y1, 0, 1, s->u0, s->v1, 1, 1, 1, s->alpha };
        q[4] = (GlesVert){ x1, y0, 0, 1, s->u1, s->v0, 1, 1, 1, s->alpha };
        q[5] = (GlesVert){ x0, y0, 0, 1, s->u0, s->v0, 1, 1, 1, s->alpha };
    }

    glUseProgram(gles_prog_2d);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(gles_2d_u_tex, 0);
    glUniform1i(gles_2d_u_use_tex, 1);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);

    GLuint vbo = gles_vbos[gles_vbo_idx];
    gles_vbo_idx = (gles_vbo_idx + 1) & (GLES_VBO_RING - 1);
    if (vbo) {
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)gles_2d_sprite_count * 6u * sizeof(GlesVert)), spr_verts, GL_STREAM_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), (const void *)offsetof(GlesVert, x));
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GlesVert), (const void *)offsetof(GlesVert, u));
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), (const void *)offsetof(GlesVert, r));
    } else {
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &spr_verts[0].x);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &spr_verts[0].u);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &spr_verts[0].r);
    }

    int i = 0;
    while (i < gles_2d_sprite_count) {
        Gles2DSprite *s = &gles_2d_sprites[i];
        int j = i + 1;
        while (j < gles_2d_sprite_count) {
            Gles2DSprite *n = &gles_2d_sprites[j];
            if (n->gl_tex != s->gl_tex || n->additive != s->additive ||
                n->tr != s->tr || n->tg != s->tg || n->tb != s->tb) break;
            j++;
        }
        glBlendFunc(GL_SRC_ALPHA, s->additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
        glBindTexture(GL_TEXTURE_2D, s->gl_tex);
        glUniform3f(gles_2d_u_tint, s->tr, s->tg, s->tb);
        glDrawArrays(GL_TRIANGLES, i * 6, (j - i) * 6);
        i = j;
    }
    if (vbo) glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUniform3f(gles_2d_u_tint, 0.0f, 0.0f, 0.0f);
}

/* Hardware GLES rendering of Scene::postRender (0x00035F74) screen transitions:
   - types 1/2 (f_000258EC): full-screen fade out / fade in
   - types 3/4 (f_00025AB0): James-Bond style black circle iris close / open around (cx, cy).
   Matches the exact corner-distance radius math of f_00025AB0 in logical pixel space. */
static void gles_draw_transition_overlay(uint32_t lw, uint32_t lh) {
    if (!gles_ready || !gles_enabled || gles_trans_type < 1 || gles_trans_type > 4) return;
    if (lw == 0u || lh == 0u) return;

    float w = (float)lw, h = (float)lh;
    float dur = gles_trans_dur;
    float t = gles_trans_t;

    /* Fade out (1) / Fade in (2) */
    if (gles_trans_type == 1 || gles_trans_type == 2) {
        float alpha;
        if (dur > 0.0001f && t < dur) {
            float p = (gles_trans_type == 2) ? (dur - t) : t;
            alpha = p / dur;
            if (alpha < 0.0f) alpha = 0.0f;
            if (alpha > 1.0f) alpha = 1.0f;
        } else {
            alpha = (gles_trans_type == 2) ? 0.0f : 1.0f;
        }
        if (alpha <= 0.002f) return;

        GlesVert q[6] = {
            { -1.0f, -1.0f, 0, 1, 0, 0, 0, 0, 0, alpha },
            {  1.0f, -1.0f, 0, 1, 0, 0, 0, 0, 0, alpha },
            {  1.0f,  1.0f, 0, 1, 0, 0, 0, 0, 0, alpha },
            { -1.0f, -1.0f, 0, 1, 0, 0, 0, 0, 0, alpha },
            {  1.0f,  1.0f, 0, 1, 0, 0, 0, 0, 0, alpha },
            { -1.0f,  1.0f, 0, 1, 0, 0, 0, 0, 0, alpha },
        };
        glUseProgram(gles_prog_2d);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUniform1i(gles_2d_u_use_tex, 0);
        glUniform3f(gles_2d_u_tint, 0.0f, 0.0f, 0.0f);
        glEnableVertexAttribArray(0);
        glDisableVertexAttribArray(1);
        glEnableVertexAttribArray(2);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].x);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].r);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glEnableVertexAttribArray(1);
        return;
    }

    /* Circle Iris Out / Closing (3) / Circle Iris In / Opening (4) */
    float cx = gles_trans_cx;
    float cy = gles_trans_cy;
    float dx = (cx > w * 0.5f) ? cx : (w - cx);
    float dy = (cy > h * 0.5f) ? cy : (h - cy);
    float max_r = sqrtf(dx * dx + dy * dy);
    float r;
    if (dur > 0.0001f && t < dur) {
        float p = (gles_trans_type == 4) ? (dur - t) : t;
        float norm = p / dur;
        if (norm < 0.0f) norm = 0.0f;
        if (norm > 1.0f) norm = 1.0f;
        r = max_r * (1.0f - norm);
    } else {
        r = (gles_trans_type == 4) ? max_r : 0.0f;
    }
    if (r >= max_r + 2.0f) return;

    glUseProgram(gles_prog_2d);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUniform1i(gles_2d_u_use_tex, 0);
    glUniform3f(gles_2d_u_tint, 0.0f, 0.0f, 0.0f);
    glEnableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    if (r <= 0.5f) {
        GlesVert q[6] = {
            { -1.0f, -1.0f, 0, 1, 0, 0, 0, 0, 0, 1.0f },
            {  1.0f, -1.0f, 0, 1, 0, 0, 0, 0, 0, 1.0f },
            {  1.0f,  1.0f, 0, 1, 0, 0, 0, 0, 0, 1.0f },
            { -1.0f, -1.0f, 0, 1, 0, 0, 0, 0, 0, 1.0f },
            {  1.0f,  1.0f, 0, 1, 0, 0, 0, 0, 0, 1.0f },
            { -1.0f,  1.0f, 0, 1, 0, 0, 0, 0, 0, 1.0f },
        };
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].x);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &q[0].r);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glEnableVertexAttribArray(1);
        return;
    }

    enum { IRIS_SEGS = 64 };
    /* Two concentric rings: 1.5px anti-aliased inner feather + solid black exterior past all corners. */
    static GlesVert iris_verts[IRIS_SEGS * 12];
    float aa_r = r + 1.5f;
    float outer_r = max_r + 16.0f;
    float inv_w = 2.0f / w;
    float inv_h = 2.0f / h;
    int nv = 0;
    for (int i = 0; i < IRIS_SEGS; i++) {
        float a0 = (float)i * (6.28318530718f / (float)IRIS_SEGS);
        float a1 = (float)(i + 1) * (6.28318530718f / (float)IRIS_SEGS);
        float c0 = cosf(a0), s0 = sinf(a0);
        float c1 = cosf(a1), s1 = sinf(a1);

        float ix0 = (cx + r * c0) * inv_w - 1.0f,       iy0 = 1.0f - (cy + r * s0) * inv_h;
        float ix1 = (cx + r * c1) * inv_w - 1.0f,       iy1 = 1.0f - (cy + r * s1) * inv_h;
        float mx0 = (cx + aa_r * c0) * inv_w - 1.0f,    my0 = 1.0f - (cy + aa_r * s0) * inv_h;
        float mx1 = (cx + aa_r * c1) * inv_w - 1.0f,    my1 = 1.0f - (cy + aa_r * s1) * inv_h;
        float ox0 = (cx + outer_r * c0) * inv_w - 1.0f, oy0 = 1.0f - (cy + outer_r * s0) * inv_h;
        float ox1 = (cx + outer_r * c1) * inv_w - 1.0f, oy1 = 1.0f - (cy + outer_r * s1) * inv_h;

        /* Inner AA feather ring (alpha 0 -> 1) */
        iris_verts[nv++] = (GlesVert){ ix0, iy0, 0, 1, 0, 0, 0, 0, 0, 0.0f };
        iris_verts[nv++] = (GlesVert){ mx0, my0, 0, 1, 0, 0, 0, 0, 0, 1.0f };
        iris_verts[nv++] = (GlesVert){ mx1, my1, 0, 1, 0, 0, 0, 0, 0, 1.0f };
        iris_verts[nv++] = (GlesVert){ ix0, iy0, 0, 1, 0, 0, 0, 0, 0, 0.0f };
        iris_verts[nv++] = (GlesVert){ mx1, my1, 0, 1, 0, 0, 0, 0, 0, 1.0f };
        iris_verts[nv++] = (GlesVert){ ix1, iy1, 0, 1, 0, 0, 0, 0, 0, 0.0f };
        /* Solid black exterior ring (alpha 1 -> 1) */
        iris_verts[nv++] = (GlesVert){ mx0, my0, 0, 1, 0, 0, 0, 0, 0, 1.0f };
        iris_verts[nv++] = (GlesVert){ ox0, oy0, 0, 1, 0, 0, 0, 0, 0, 1.0f };
        iris_verts[nv++] = (GlesVert){ ox1, oy1, 0, 1, 0, 0, 0, 0, 0, 1.0f };
        iris_verts[nv++] = (GlesVert){ mx0, my0, 0, 1, 0, 0, 0, 0, 0, 1.0f };
        iris_verts[nv++] = (GlesVert){ ox1, oy1, 0, 1, 0, 0, 0, 0, 0, 1.0f };
        iris_verts[nv++] = (GlesVert){ mx1, my1, 0, 1, 0, 0, 0, 0, 0, 1.0f };
    }
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &iris_verts[0].x);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlesVert), &iris_verts[0].r);
    glDrawArrays(GL_TRIANGLES, 0, nv);
    glEnableVertexAttribArray(1);
}

/* Composite current frame (3D HD FBO + 2D HUD, or pure 2D) onto the default window framebuffer. */
static void gles_composite_to_screen(Context *ctx, SDL_Window *win, uint32_t fb_addr, uint32_t lw, uint32_t lh, int upload_2d) {
    if (!gles_ready) return;
    gles_flush_batch();
    if (gles_discard_fb && gles_frame_tris > 0 && gles_fbo) {
        static const GLenum depth_att = GL_DEPTH_ATTACHMENT;
        glBindFramebuffer(GL_FRAMEBUFFER, gles_fbo);
        gles_discard_fb(GL_FRAMEBUFFER, 1, &depth_att);
    }

    int ww = 480, wh = 640;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, ww, wh);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    /* Preserve exact logical aspect ratio (lw:lh) inside (ww:wh) so extreme
       aspect ratios (>3:1 wide or >4:1 tall, where lw/lh clamp at NGA_MAX_FB_*)
       and mid-drag resize frames never stretch the image. */
    int vx = 0, vy = 0, vw = ww, vh = wh;
    if (lw > 0 && lh > 0 && ww > 0 && wh > 0) {
        double win_asp = (double)ww / (double)wh;
        double fb_asp  = (double)lw / (double)lh;
        if (win_asp > fb_asp * 1.005) {
            vw = (int)((double)wh * fb_asp + 0.5);
            if (vw > ww) vw = ww;
            vx = (ww - vw) / 2;
        } else if (fb_asp > win_asp * 1.005) {
            vh = (int)((double)ww / fb_asp + 0.5);
            if (vh > wh) vh = wh;
            vy = (wh - vh) / 2;
        }
    }
    glViewport(vx, vy, vw, vh);

    static uint32_t rgba_2d[NGA_MAX_FB_PIX];
    static uint16_t ov_prev16[NGA_MAX_FB_PIX];
    static uint32_t ov_prev_w = 0, ov_prev_h = 0;
    static int ov_prev_valid = 0, ov_prev_has = 0;
    static int has_2d_overlay = 0;
    static int is_popup_over_3d = 0;
    int skip_ov_upload = 0;
    uint32_t npix = lw * lh;
    if (upload_2d && fb_addr && npix > 0 && npix <= NGA_MAX_FB_PIX) {
        has_2d_overlay = 0;
        is_popup_over_3d = 0;
        if (gles_enabled && gles_frame_tris > 0) {
            gles_had_3d_scene = 1;
            if (gles_2d_sprite_count == 0 && gles_sentinel_active) {
                int ov_same = (ov_prev_valid && ov_prev_has && ov_prev_w == lw && ov_prev_h == lh);
                if (ov_same) {
                    uint32_t i = 0;
                    while (i < npix) {
                        uint32_t a = fb_addr + i * 2u;
                        uint32_t off = a & (PAGE_SIZE - 1u);
                        uint8_t *rp = read_pages[a >> PAGE_SHIFT];
                        if (__builtin_expect(rp != NULL && (off & 1u) == 0u, 1)) {
                            uint32_t chunk = (PAGE_SIZE - off) >> 1;
                            if (chunk > npix - i) chunk = npix - i;
                            if (memcmp(ov_prev16 + i, rp + off, (size_t)chunk * 2u) != 0) {
                                ov_same = 0;
                                break;
                            }
                            i += chunk;
                        } else {
                            ov_same = 0;
                            break;
                        }
                    }
                }
                if (ov_same) {
                    has_2d_overlay = ov_prev_has;
                    skip_ov_upload = 1;
                } else {
                    uint32_t i = 0;
                    int all_fast = 1;
                    while (i < npix) {
                        uint32_t a = fb_addr + i * 2u;
                        uint32_t off = a & (PAGE_SIZE - 1u);
                        uint8_t *rp = read_pages[a >> PAGE_SHIFT];
                        if (__builtin_expect(rp != NULL && (off & 1u) == 0u, 1)) {
                            uint32_t chunk = (PAGE_SIZE - off) >> 1;
                            if (chunk > npix - i) chunk = npix - i;
                            const uint16_t *src16 = (const uint16_t *)(rp + off);
                            uint32_t *out32 = rgba_2d + i;
                            uint32_t k = has_2d_overlay ? 0 : gles_skip_empty(src16, chunk);
                            if (!has_2d_overlay && k < chunk) {
                                memset(rgba_2d, 0, (size_t)(i+k) * sizeof(*rgba_2d));
                                has_2d_overlay = 1;
                            }
                            for (; k < chunk; ++k) {
                                uint16_t px = src16[k];
                                out32[k] = px == GLES_SENTINEL ? 0 : gles_rgb565_to_rgba8888(px, 255);
                            }
                            i += chunk;
                        } else {
                            all_fast = 0;
                            uint16_t px = (uint16_t)(host_read8(ctx, a) | ((uint16_t)host_read8(ctx, a + 1u) << 8));
                            ov_prev16[i] = px;
                            if (px != GLES_SENTINEL) {
                                if (!has_2d_overlay) memset(rgba_2d, 0, (size_t)i * sizeof(*rgba_2d));
                                rgba_2d[i] = gles_rgb565_to_rgba8888(px, 255);
                                has_2d_overlay = 1;
                            } else {
                                rgba_2d[i] = 0;
                            }
                            i++;
                        }
                    }
                    ov_prev_w = lw;
                    ov_prev_h = lh;
                    ov_prev_has = has_2d_overlay;
                    if (has_2d_overlay && all_fast) {
                        for (uint32_t _ci = 0; _ci < npix; ) {
                            uint32_t _a = fb_addr + _ci * 2u, _off = _a & (PAGE_SIZE - 1u);
                            uint8_t *_rp = read_pages[_a >> PAGE_SHIFT];
                            uint32_t _ch = (PAGE_SIZE - _off) >> 1; if (_ch > npix - _ci) _ch = npix - _ci;
                            memcpy(ov_prev16 + _ci, _rp + _off, (size_t)_ch * 2u); _ci += _ch;
                        }
                    }
                    ov_prev_valid = (has_2d_overlay && all_fast);
                }
            }
        } else {
            ov_prev_valid = 0;
            uint32_t dark_cnt = 0;
            uint32_t i = 0;
#ifdef __vita__
            if (bbv_parallel(fb_addr,npix,rgba_2d,&dark_cnt)) i=npix;
#endif
            while (i < npix) {
                uint32_t a = fb_addr + i * 2u;
                uint32_t off = a & (PAGE_SIZE - 1u);
                uint8_t *rp = read_pages[a >> PAGE_SHIFT];
                if (__builtin_expect(rp != NULL && (off & 1u) == 0u, 1)) {
                    uint32_t chunk = (PAGE_SIZE - off) >> 1;
                    if (chunk > npix - i) chunk = npix - i;
                    const uint16_t *src16 = (const uint16_t *)(rp + off);
                    uint32_t *out32 = rgba_2d + i;
                    dark_cnt += gles_decode_2d(out32, src16, chunk);
                    i += chunk;
                } else {
                    uint16_t px = (uint16_t)(host_read8(ctx, a) | ((uint16_t)host_read8(ctx, a + 1u) << 8));
                    if (px == 0 || px == GLES_SENTINEL) dark_cnt++;
                    rgba_2d[i] = gles_rgb565_to_rgba8888(px, 255);
                    i++;
                }
            }
            if (gles_enabled && gles_had_3d_scene && dark_cnt > (npix * 55u) / 100u && dark_cnt < npix - 256u) {
                is_popup_over_3d = 1;
                if (gles_2d_sprite_count == 0) {
                    for (uint32_t i = 0; i < npix; i++) {
                        if ((rgba_2d[i] & 0x00FFFFFFu) == 0u || (rgba_2d[i] & 0x00FFFFFFu) == 0x00080000u)
                            rgba_2d[i] = 0;
                    }
                    has_2d_overlay = 1;
                }
            } else {
                if (dark_cnt < (npix * 30u) / 100u) gles_had_3d_scene = 0;
                has_2d_overlay = 1;
            }
        }
        if (has_2d_overlay && !skip_ov_upload) {
            gles_recreate_2d_tex(lw, lh);
            glBindTexture(GL_TEXTURE_2D, gles_tex_2d);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)lw, (GLsizei)lh, GL_RGBA, GL_UNSIGNED_BYTE, rgba_2d);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
        }
    }

    int drew_gles_scene = 0;
    if (gles_enabled && (gles_frame_tris > 0 || is_popup_over_3d)) {
        if (!(gles_death_scene_active && gles_frame_max_y < -0.72f)) {
            glBindTexture(GL_TEXTURE_2D, gles_fbo_color);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gles_tex_linear ? GL_LINEAR : GL_NEAREST);
            gles_draw_quad_2d_tint(gles_fbo_color, 1, 0, is_popup_over_3d ? 0.50f : 1.0f);
        }
        if (gles_2d_sprite_count > 0) {
            gles_draw_2d_sprites();
        } else if (has_2d_overlay) {
            gles_draw_quad_2d(gles_tex_2d, 0, 1);
        }
        drew_gles_scene = 1;
    } else if (gles_bg_zoom_cover && gles_2d_sprite_count > 0) {
        /* Loading screen (pure 2D, sprites captured): draw sprites only —
           backdrop sprite scaled, bar/text sprites at normal scale.
           The flattened fb quad is skipped (scaling it would zoom all). */
        gles_draw_2d_sprites();
        drew_gles_scene = 1;
    } else if (has_2d_overlay) {
        gles_draw_quad_2d(gles_tex_2d, 0, 0);
    }

    if (drew_gles_scene && gles_trans_type >= 1 && gles_trans_type <= 4) {
        gles_draw_transition_overlay(lw, lh);
    }
    gles_trans_type = 0;

    glViewport(0, 0, ww, wh);
}

#endif /* NGA_GLES_RENDERER_H */
