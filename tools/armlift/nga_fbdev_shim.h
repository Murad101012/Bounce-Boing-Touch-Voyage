/* Self-contained Linux fbdev + evdev shim for CLI-only / headless Linux devices
 * (e.g., postmarketOS on Nokia 8000 4G) without SDL3, X11, Wayland, or Mesa dev packages.
 * Enabled when compiled with -DNGA_FBDEV.
 */
#ifndef NGA_FBDEV_SHIM_H
#define NGA_FBDEV_SHIM_H

#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define SDL_INIT_VIDEO   0x00000020u
#define SDL_INIT_AUDIO   0x00000010u
#define SDL_INIT_GAMEPAD 0x00002000u
#define SDL_INIT_SENSOR  0x00008000u

#define SDL_WINDOW_OPENGL     0x00000002u
#define SDL_WINDOW_RESIZABLE  0x00000020u
#define SDL_WINDOW_FULLSCREEN 0x00000001u
#define SDL_WINDOW_HIDDEN     0x00000008u

#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK 0xFFFFFFFFu
#define SDL_AUDIO_S16 0x8010u

#define SDL_GL_CONTEXT_PROFILE_MASK  21
#define SDL_GL_CONTEXT_PROFILE_ES    4
#define SDL_GL_CONTEXT_MAJOR_VERSION 17
#define SDL_GL_CONTEXT_MINOR_VERSION 18
#define SDL_GL_DEPTH_SIZE            6
#define SDL_GL_DOUBLEBUFFER          5

#define SDL_BUTTON_LEFT   1
#define SDL_TOUCH_MOUSEID ((uint32_t)-1)
#define SDL_ORIENTATION_LANDSCAPE_FLIPPED 3

typedef uint32_t SDL_WindowFlags;
typedef uint32_t SDL_JoystickID;
typedef uint32_t SDL_DisplayID;
typedef uint64_t SDL_FingerID;
typedef uint32_t SDL_SensorID;
typedef uint8_t Uint8;
typedef int SDL_Window;
typedef int SDL_Gamepad;
typedef int SDL_Sensor;
typedef int SDL_AudioStream;
typedef struct { int format; int channels; int freq; } SDL_AudioSpec;

typedef enum {
    SDL_SCANCODE_UNKNOWN = 0,
    SDL_SCANCODE_A = 4, SDL_SCANCODE_C = 6, SDL_SCANCODE_D = 7, SDL_SCANCODE_E = 8,
    SDL_SCANCODE_Q = 20, SDL_SCANCODE_S = 22, SDL_SCANCODE_W = 26, SDL_SCANCODE_X = 27,
    SDL_SCANCODE_Z = 29,
    SDL_SCANCODE_1 = 30, SDL_SCANCODE_2 = 31, SDL_SCANCODE_3 = 32, SDL_SCANCODE_4 = 33,
    SDL_SCANCODE_5 = 34, SDL_SCANCODE_6 = 35, SDL_SCANCODE_7 = 36, SDL_SCANCODE_8 = 37,
    SDL_SCANCODE_9 = 38, SDL_SCANCODE_0 = 39,
    SDL_SCANCODE_RETURN = 40, SDL_SCANCODE_ESCAPE = 41, SDL_SCANCODE_BACKSPACE = 42,
    SDL_SCANCODE_TAB = 43, SDL_SCANCODE_SPACE = 44,
    SDL_SCANCODE_RIGHT = 79, SDL_SCANCODE_LEFT = 80, SDL_SCANCODE_DOWN = 81, SDL_SCANCODE_UP = 82,
    SDL_SCANCODE_KP_ENTER = 88,
    SDL_SCANCODE_LSHIFT = 225, SDL_SCANCODE_RSHIFT = 229,
    SDL_SCANCODE_AC_BACK = 270,
    SDL_SCANCODE_COUNT = 512
} SDL_Scancode;

typedef enum {
    SDL_GAMEPAD_BUTTON_SOUTH = 0,
    SDL_GAMEPAD_BUTTON_EAST = 1,
    SDL_GAMEPAD_BUTTON_WEST = 2,
    SDL_GAMEPAD_BUTTON_NORTH = 3,
    SDL_GAMEPAD_BUTTON_BACK = 4,
    SDL_GAMEPAD_BUTTON_START = 6,
    SDL_GAMEPAD_BUTTON_LEFT_STICK = 7,
    SDL_GAMEPAD_BUTTON_RIGHT_STICK = 8,
    SDL_GAMEPAD_BUTTON_LEFT_SHOULDER = 9,
    SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER = 10,
    SDL_GAMEPAD_BUTTON_DPAD_UP = 11,
    SDL_GAMEPAD_BUTTON_DPAD_DOWN = 12,
    SDL_GAMEPAD_BUTTON_DPAD_LEFT = 13,
    SDL_GAMEPAD_BUTTON_DPAD_RIGHT = 14,
    SDL_GAMEPAD_BUTTON_COUNT = 21
} SDL_GamepadButton;

enum {
    SDL_GAMEPAD_AXIS_LEFTX = 0,
    SDL_GAMEPAD_AXIS_LEFTY = 1,
    SDL_GAMEPAD_AXIS_RIGHTX = 2
};

enum {
    SDL_EVENT_QUIT = 0x100,
    SDL_EVENT_WINDOW_RESIZED = 0x206,
    SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED = 0x207,
    SDL_EVENT_KEY_DOWN = 0x300,
    SDL_EVENT_KEY_UP = 0x301,
    SDL_EVENT_MOUSE_BUTTON_DOWN = 0x401,
    SDL_EVENT_GAMEPAD_AXIS_MOTION = 0x650,
    SDL_EVENT_GAMEPAD_BUTTON_DOWN = 0x651,
    SDL_EVENT_GAMEPAD_BUTTON_UP = 0x652,
    SDL_EVENT_GAMEPAD_ADDED = 0x653,
    SDL_EVENT_GAMEPAD_REMOVED = 0x654,
    SDL_EVENT_FINGER_DOWN = 0x700,
    SDL_EVENT_FINGER_UP = 0x701,
    SDL_EVENT_FINGER_MOTION = 0x702,
    SDL_EVENT_FINGER_CANCELED = 0x703
};

typedef struct {
    uint32_t type;
    union {
        struct { SDL_Scancode scancode; int repeat; } key;
        struct { uint8_t button; uint32_t which; float x, y; } button;
        struct { uint8_t button; uint32_t which; } gbutton;
        struct { uint8_t axis; int16_t value; uint32_t which; } gaxis;
        struct { uint32_t which; } gdevice;
        struct { SDL_FingerID fingerID; float x, y; } tfinger;
    };
} SDL_Event;

static int nga_fb_fd = -1;
static uint8_t *nga_fb_map = NULL;
static size_t nga_fb_map_sz = 0;
static struct fb_var_screeninfo nga_fb_vinfo;
static struct fb_fix_screeninfo nga_fb_finfo;
static uint32_t *nga_fb_stage = NULL;
static uint32_t *nga_fb_front = NULL;
static uint32_t nga_fb_stage_w = 0, nga_fb_stage_h = 0;
static int nga_fb_dummy_win = 1;
static int nga_tty_fd = -1;
static int nga_tty_kd_set = 0;
static pthread_mutex_t nga_fb_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t nga_fb_cv = PTHREAD_COND_INITIALIZER;
static int nga_fb_dirty = 0;
static int nga_fb_stop = 0;
static int nga_fb_thread_started = 0;
static pthread_t nga_fb_thread;

static void *nga_fbdev_present_worker(void *arg) {
    (void)arg;
    uint32_t stride = nga_fb_finfo.line_length;
    uint32_t bpp = nga_fb_vinfo.bits_per_pixel;
    uint32_t w = nga_fb_stage_w, h = nga_fb_stage_h;
    uint32_t *local = (uint32_t *)malloc((size_t)w * h * sizeof(uint32_t));
    if (!local) return NULL;
    for (;;) {
        pthread_mutex_lock(&nga_fb_mtx);
        while (!nga_fb_dirty && !nga_fb_stop) {
            pthread_cond_wait(&nga_fb_cv, &nga_fb_mtx);
        }
        if (nga_fb_stop) {
            pthread_mutex_unlock(&nga_fb_mtx);
            break;
        }
        memcpy(local, nga_fb_front, (size_t)w * h * sizeof(uint32_t));
        nga_fb_dirty = 0;
        pthread_mutex_unlock(&nga_fb_mtx);

        if (bpp == 32u) {
            if (stride == w * 4u) {
                memcpy(nga_fb_map, local, (size_t)w * h * 4u);
            } else {
                for (uint32_t y = 0; y < h; y++) {
                    memcpy(nga_fb_map + y * stride, local + y * w, (size_t)w * 4u);
                }
            }
        } else if (bpp == 16u) {
            for (uint32_t y = 0; y < h; y++) {
                uint16_t *dst = (uint16_t *)(nga_fb_map + y * stride);
                const uint32_t *src = local + y * w;
                for (uint32_t x = 0; x < w; x++) {
                    uint32_t c = src[x];
                    dst[x] = (uint16_t)((((c >> 16) & 0xF8u) << 8) |
                                        (((c >> 8) & 0xFCu) << 3) |
                                        ((c & 0xF8u) >> 3));
                }
            }
        }
        nga_fb_vinfo.activate = FB_ACTIVATE_NOW;
        ioctl(nga_fb_fd, FBIOPAN_DISPLAY, &nga_fb_vinfo);
    }
    free(local);
    return NULL;
}

static void nga_fbdev_restore_tty(void) {
    if (nga_fb_thread_started) {
        pthread_mutex_lock(&nga_fb_mtx);
        nga_fb_stop = 1;
        pthread_cond_signal(&nga_fb_cv);
        pthread_mutex_unlock(&nga_fb_mtx);
        nga_fb_thread_started = 0;
    }
    if (nga_tty_fd >= 0) {
        if (nga_tty_kd_set) ioctl(nga_tty_fd, KDSETMODE, KD_TEXT);
        const char *show_cur = "\033[?25h\033[0m";
        (void)!write(nga_tty_fd, show_cur, strlen(show_cur));
        close(nga_tty_fd);
        nga_tty_fd = -1;
        nga_tty_kd_set = 0;
    }
}

static int nga_ev_fds[16];
static int nga_ev_nfds = 0;
static int nga_ev_inited = 0;
static int nga_ev_debug = -1;

static inline const char *SDL_GetError(void) { return "fbdev/evdev"; }
static inline void SDL_free(void *p) { free(p); }
static inline int SDL_Init(uint32_t flags) { (void)flags; return 1; }
static inline int SDL_InitSubSystem(uint32_t flags) { (void)flags; return 0; }
static inline int SDL_GL_SetAttribute(int a, int v) { (void)a; (void)v; return 1; }
static inline int SDL_GL_SetSwapInterval(int v) { (void)v; return 1; }
static inline void SDL_SetWindowTitle(SDL_Window *w, const char *t) { (void)w; (void)t; }
static inline void SDL_SetWindowFullscreen(SDL_Window *w, bool fs) { (void)w; (void)fs; }
static inline void SDL_SetWindowSize(SDL_Window *w, int ww, int wh) { (void)w; (void)ww; (void)wh; }
static inline void SDL_SyncWindow(SDL_Window *w) { (void)w; }
static inline SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *w) { (void)w; return 1; }
static inline int SDL_GetCurrentDisplayOrientation(SDL_DisplayID d) { (void)d; return 0; }
static inline SDL_JoystickID *SDL_GetGamepads(int *cnt) { if (cnt) *cnt = 0; return NULL; }
static inline SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) { (void)id; return NULL; }
static inline void SDL_CloseGamepad(SDL_Gamepad *g) { (void)g; }
static inline SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *g) { (void)g; return 0; }
static inline const char *SDL_GetGamepadName(SDL_Gamepad *g) { (void)g; return ""; }

static inline SDL_AudioStream *SDL_OpenAudioDeviceStream(uint32_t dev, const SDL_AudioSpec *sp, void *cb, void *ud) {
    (void)dev; (void)sp; (void)cb; (void)ud; return NULL;
}
static inline void SDL_PauseAudioStreamDevice(SDL_AudioStream *s) { (void)s; }
static inline void SDL_ResumeAudioStreamDevice(SDL_AudioStream *s) { (void)s; }
static inline int SDL_GetAudioStreamQueued(SDL_AudioStream *s) { (void)s; return 0; }
static inline int SDL_PutAudioStreamData(SDL_AudioStream *s, const void *b, int l) { (void)s; (void)b; (void)l; return 1; }

static inline uint32_t SDL_GetTicks(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull);
}
static inline void SDL_DelayNS(uint64_t ns) {
    struct timespec req = { (time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull) };
    nanosleep(&req, NULL);
}
static inline void SDL_DelayPrecise(uint64_t ns) { SDL_DelayNS(ns); }
static inline void SDL_Delay(uint32_t ms) { SDL_DelayNS((uint64_t)ms * 1000000ull); }

static inline const char *SDL_GetScancodeName(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_UP: return "UP";
    case SDL_SCANCODE_DOWN: return "DOWN";
    case SDL_SCANCODE_LEFT: return "LEFT";
    case SDL_SCANCODE_RIGHT: return "RIGHT";
    case SDL_SCANCODE_RETURN: return "ENTER";
    case SDL_SCANCODE_SPACE: return "SPACE";
    case SDL_SCANCODE_LSHIFT: return "LSHIFT";
    case SDL_SCANCODE_TAB: return "TAB";
    default: return "KEY";
    }
}

static SDL_Window *SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags) {
    (void)title; (void)w; (void)h; (void)flags;
    const char *fbdev = getenv("NGA_FBDEV_PATH");
    if (!fbdev || !fbdev[0]) fbdev = "/dev/fb0";
    nga_fb_fd = open(fbdev, O_RDWR);
    if (nga_fb_fd < 0) return NULL;
    if (ioctl(nga_fb_fd, FBIOGET_VSCREENINFO, &nga_fb_vinfo) < 0 ||
        ioctl(nga_fb_fd, FBIOGET_FSCREENINFO, &nga_fb_finfo) < 0) {
        close(nga_fb_fd);
        nga_fb_fd = -1;
        return NULL;
    }
    nga_fb_map_sz = nga_fb_finfo.smem_len;
    nga_fb_map = (uint8_t *)mmap(NULL, nga_fb_map_sz, PROT_READ | PROT_WRITE, MAP_SHARED, nga_fb_fd, 0);
    if (nga_fb_map == MAP_FAILED) {
        nga_fb_map = NULL;
        close(nga_fb_fd);
        nga_fb_fd = -1;
        return NULL;
    }
    nga_fb_stage_w = nga_fb_vinfo.xres ? nga_fb_vinfo.xres : 240u;
    nga_fb_stage_h = nga_fb_vinfo.yres ? nga_fb_vinfo.yres : 320u;
    nga_fb_stage = (uint32_t *)calloc((size_t)nga_fb_stage_w * nga_fb_stage_h, sizeof(uint32_t));
    nga_fb_front = (uint32_t *)calloc((size_t)nga_fb_stage_w * nga_fb_stage_h, sizeof(uint32_t));
    if (nga_fb_front && pthread_create(&nga_fb_thread, NULL, nga_fbdev_present_worker, NULL) == 0) {
        pthread_detach(nga_fb_thread);
        nga_fb_thread_started = 1;
    }
    {
        static const char *const ttys[] = { "/dev/tty", "/dev/tty1", "/dev/tty0" };
        for (int ti = 0; ti < 3; ti++) {
            int fd = open(ttys[ti], O_RDWR);
            if (fd < 0) continue;
            if (ioctl(fd, KDSETMODE, KD_GRAPHICS) == 0) {
                nga_tty_fd = fd;
                nga_tty_kd_set = 1;
                const char *hide_cur = "\033[2J\033[H\033[?25l";
                (void)!write(fd, hide_cur, strlen(hide_cur));
                fprintf(stderr, "fbdev: set KD_GRAPHICS on %s\n", ttys[ti]);
                break;
            }
            close(fd);
        }
        atexit(nga_fbdev_restore_tty);
    }
    fprintf(stderr, "fbdev: opened %s (%ux%u %ubpp stride=%u)\n",
            fbdev, nga_fb_stage_w, nga_fb_stage_h, nga_fb_vinfo.bits_per_pixel, nga_fb_finfo.line_length);
    return &nga_fb_dummy_win;
}

static inline void SDL_GetWindowSizeInPixels(SDL_Window *w, int *ww, int *wh) {
    (void)w;
    if (ww) *ww = (int)(nga_fb_stage_w ? nga_fb_stage_w : 240u);
    if (wh) *wh = (int)(nga_fb_stage_h ? nga_fb_stage_h : 320u);
}
static inline void SDL_GetWindowSize(SDL_Window *w, int *ww, int *wh) {
    SDL_GetWindowSizeInPixels(w, ww, wh);
}

static void nga_evdev_init(void) {
    if (nga_ev_inited) return;
    nga_ev_inited = 1;
    nga_ev_debug = getenv("NGA_EVDEV_DEBUG") != NULL;
    DIR *d = opendir("/dev/input");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && nga_ev_nfds < 16) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[128];
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd >= 0) {
            char name[64] = {0};
            ioctl(fd, EVIOCGNAME(sizeof(name)), name);
            if (!strstr(name, "pwrkey")) {
                ioctl(fd, EVIOCGRAB, (void *)1);
            }
            nga_ev_fds[nga_ev_nfds++] = fd;
        }
    }
    closedir(d);
}

static SDL_Scancode nga_evdev_map_key(uint16_t code) {
    switch (code) {
    case KEY_UP:         return SDL_SCANCODE_UP;
    case KEY_DOWN:       return SDL_SCANCODE_DOWN;
    case KEY_LEFT:       return SDL_SCANCODE_LEFT;
    case KEY_RIGHT:      return SDL_SCANCODE_RIGHT;
    case KEY_W:          return SDL_SCANCODE_W;
    case KEY_S:          return SDL_SCANCODE_S;
    case KEY_A:          return SDL_SCANCODE_A;
    case KEY_D:          return SDL_SCANCODE_D;
    case KEY_ENTER:
    case KEY_KPENTER:
    case KEY_OK:
    case KEY_SELECT:
    case KEY_REPLY:      return SDL_SCANCODE_RETURN;
    case 697:            return SDL_SCANCODE_Z;         /* Nokia 8000 Left Softkey (LSK / Ok / Pause) */
    case 696:            return SDL_SCANCODE_X;         /* Nokia 8000 Right Softkey (RSK / Back) */
    case KEY_SPACE:
    case KEY_NUMERIC_POUND:
    case 445:            /* Nokia 8000 Green Call key -> Jump */
    case KEY_CAMERA:
    case KEY_5:
    case KEY_NUMERIC_5:  return SDL_SCANCODE_SPACE;
    case KEY_LEFTSHIFT:
    case KEY_RIGHTSHIFT:
    case KEY_NUMERIC_STAR:
    case KEY_MENU:       /* Nokia 8000 Menu/Assistant key -> Change Form */
    case KEY_1:
    case KEY_NUMERIC_1:  return SDL_SCANCODE_LSHIFT;
    case KEY_ESC:
    case KEY_BACK:
    case KEY_BACKSPACE:
    case KEY_CANCEL:
    case KEY_EXIT:       return SDL_SCANCODE_BACKSPACE;
    case KEY_TAB:
    case KEY_0:
    case KEY_NUMERIC_0:  return SDL_SCANCODE_TAB;
    case KEY_Q:          return SDL_SCANCODE_Q;
    case KEY_E:          return SDL_SCANCODE_E;
    case KEY_C:          return SDL_SCANCODE_C;
    case KEY_X:          return SDL_SCANCODE_X;
    case KEY_Z:          return SDL_SCANCODE_Z;
    case KEY_2:
    case KEY_NUMERIC_2:  return SDL_SCANCODE_UP;
    case KEY_8:
    case KEY_NUMERIC_8:  return SDL_SCANCODE_DOWN;
    case KEY_4:
    case KEY_NUMERIC_4:  return SDL_SCANCODE_LEFT;
    case KEY_6:
    case KEY_NUMERIC_6:  return SDL_SCANCODE_RIGHT;
    case KEY_3:          return SDL_SCANCODE_3;
    case KEY_7:          return SDL_SCANCODE_7;
    case KEY_9:          return SDL_SCANCODE_9;
    default:             return SDL_SCANCODE_UNKNOWN;
    }
}

static int SDL_PollEvent(SDL_Event *ev) {
    nga_evdev_init();
    for (int i = 0; i < nga_ev_nfds; i++) {
        struct input_event ie;
        while (read(nga_ev_fds[i], &ie, sizeof(ie)) == (ssize_t)sizeof(ie)) {
            if (ie.type != EV_KEY) continue;
            if (nga_ev_debug) {
                fprintf(stderr, "evdev: code=%u val=%d\n", ie.code, ie.value);
            }
            if (ie.value == 2) continue; /* repeat */
            if (ie.code == 446 && ie.value == 1) { /* Nokia 8000 Red Hangup key -> clean quit */
                memset(ev, 0, sizeof(*ev));
                ev->type = SDL_EVENT_QUIT;
                return 1;
            }
            SDL_Scancode sc = nga_evdev_map_key(ie.code);
            if (sc == SDL_SCANCODE_UNKNOWN) continue;
            memset(ev, 0, sizeof(*ev));
            ev->type = ie.value ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            ev->key.scancode = sc;
            ev->key.repeat = 0;
            return 1;
        }
    }
    return 0;
}

static void SDL_GL_SwapWindow(SDL_Window *w) {
    (void)w;
    if (!nga_fb_map || !nga_fb_stage) return;
    if (nga_fb_thread_started && nga_fb_front) {
        pthread_mutex_lock(&nga_fb_mtx);
        uint32_t *tmp = nga_fb_front;
        nga_fb_front = nga_fb_stage;
        nga_fb_stage = tmp;
        nga_fb_dirty = 1;
        pthread_cond_signal(&nga_fb_cv);
        pthread_mutex_unlock(&nga_fb_mtx);
        return;
    }
    uint32_t stride = nga_fb_finfo.line_length;
    uint32_t bpp = nga_fb_vinfo.bits_per_pixel;
    if (bpp == 32u) {
        for (uint32_t y = 0; y < nga_fb_stage_h; y++) {
            memcpy(nga_fb_map + y * stride, nga_fb_stage + y * nga_fb_stage_w, (size_t)nga_fb_stage_w * 4u);
        }
    } else if (bpp == 16u) {
        for (uint32_t y = 0; y < nga_fb_stage_h; y++) {
            uint16_t *dst = (uint16_t *)(nga_fb_map + y * stride);
            const uint32_t *src = nga_fb_stage + y * nga_fb_stage_w;
            for (uint32_t x = 0; x < nga_fb_stage_w; x++) {
                uint32_t c = src[x];
                dst[x] = (uint16_t)((((c >> 16) & 0xF8u) << 8) |
                                    (((c >> 8) & 0xFCu) << 3) |
                                    ((c & 0xF8u) >> 3));
            }
        }
    }
    nga_fb_vinfo.activate = FB_ACTIVATE_NOW;
    ioctl(nga_fb_fd, FBIOPAN_DISPLAY, &nga_fb_vinfo);
}

/* Minimal GLES renderer stub interface for fbdev 240x320 native software mode */
static int gles_res_preset = 0;
static uint32_t gles_fbo_w = 240u, gles_fbo_h = 320u;
static int gles_tex_linear = 0;
static int gles_persp_fix = 0;
static char gles_renderer_name[128] = "FBDEV 240x320";
static char gles_renderer_short[64] = "FBDEV CPU";
static char gles_vendor_name[64] = "Linux";
static int gles_frame_tris = 0;
static int gles_death_scene_active = 0;
static int gles_had_3d_scene = 0;
static int gles_pending_clear = 0;
static uint32_t gles_clear_argb = 0xFF000000u;
static int gles_clear_z = 1;
static int gles_sentinel_active = 0;
static int gles_2d_sprite_count = 0;
static uint32_t gles_active_vp_scale = 1u;
static float gles_near_p = 32.0f, gles_far_p = 26384.0f;
static float gles_vp_cx = 120.0f, gles_vp_cy = 160.0f, gles_vp_focal = 120.0f;
static float gles_cam_R_flt[9], gles_cam_T_flt[3], gles_cam_err[3], gles_obj_err[3];
static int32_t gles_cam_R_fix[9], gles_cam_T_fix[3];
static int gles_cam_err_valid = 0;
static int gles_ready = 0;

static inline int gles_init_gl(SDL_Window *win, uint32_t lw, uint32_t lh) {
    (void)win; (void)lw; (void)lh;
    gles_ready = 1;
    return 1;
}
static inline void gles_update_fbo_for_window(SDL_Window *win, uint32_t lw, uint32_t lh) {
    (void)win; (void)lw; (void)lh;
}

#endif /* NGA_FBDEV_SHIM_H */

#ifdef NGA_FBDEV_RENDER
#ifndef NGA_FBDEV_RENDER_DONE
#define NGA_FBDEV_RENDER_DONE

static inline void gles_submit_nr_tris(Context *ctx, uint32_t fb_addr, uint32_t fb_w, uint32_t fb_h) {
    (void)ctx; (void)fb_addr; (void)fb_w; (void)fb_h;
}
static inline void gles_submit_2d_sprite(Context *ctx, uint32_t fb_addr, uint32_t fb_w, uint32_t fb_h) {
    (void)ctx; (void)fb_addr; (void)fb_w; (void)fb_h;
}

static void gles_composite_to_screen(Context *ctx, SDL_Window *win, uint32_t fb_addr, uint32_t lw, uint32_t lh, int upload_2d) {
    (void)win; (void)upload_2d;
    gles_enabled = 0;
    if (!nga_fb_stage || !fb_addr || !lw || !lh) return;
    static uint32_t lut565[65536];
    static int lut_ready = 0;
    if (!lut_ready) {
        lut_ready = 1;
        for (uint32_t px = 0; px < 65536u; px++) {
            uint32_t r = (px >> 11) & 0x1Fu;
            uint32_t g = (px >> 5) & 0x3Fu;
            uint32_t b = px & 0x1Fu;
            r = (r << 3) | (r >> 2);
            g = (g << 2) | (g >> 4);
            b = (b << 3) | (b >> 2);
            lut565[px] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    uint32_t dw = nga_fb_stage_w, dh = nga_fb_stage_h;
    uint32_t ox = (dw > lw) ? (dw - lw) / 2u : 0u;
    uint32_t oy = (dh > lh) ? (dh - lh) / 2u : 0u;
    uint32_t cw = (lw < dw) ? lw : dw;
    uint32_t ch = (lh < dh) ? lh : dh;
    if (ox == 0u && oy == 0u && lw == dw && lh == dh) {
        uint32_t npix = lw * lh, i = 0;
        while (i < npix) {
            uint32_t a = fb_addr + i * 2u;
            uint32_t off = a & 4095u;
            uint8_t *rp = read_pages[a >> 12];
            if (rp && (off & 1u) == 0u) {
                uint32_t chunk = (4096u - off) >> 1;
                if (chunk > npix - i) chunk = npix - i;
                const uint16_t *src = (const uint16_t *)(rp + off);
                uint32_t *dst = nga_fb_stage + i;
                for (uint32_t k = 0; k < chunk; k++) dst[k] = lut565[src[k]];
                i += chunk;
            } else {
                uint16_t px = (uint16_t)(host_read8(ctx, a) | ((uint16_t)host_read8(ctx, a + 1u) << 8));
                nga_fb_stage[i++] = lut565[px];
            }
        }
        return;
    }
    for (uint32_t y = 0; y < ch; y++) {
        uint32_t *dst = nga_fb_stage + (oy + y) * dw + ox;
        for (uint32_t x = 0; x < cw; x++) {
            uint32_t a = fb_addr + (y * lw + x) * 2u;
            uint8_t *rp = read_pages[a >> 12];
            uint16_t px = rp ? *(const uint16_t *)(rp + (a & 4095u))
                             : (uint16_t)(host_read8(ctx, a) | ((uint16_t)host_read8(ctx, a + 1u) << 8));
            dst[x] = lut565[px];
        }
    }
}

static inline void gles_ui_begin(int rw, int rh) { (void)rw; (void)rh; }
static inline void gles_ui_flush(void) {}
static inline void gles_ui_rect(float x, float y, float w, float h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!nga_fb_stage || a == 0) return;
    int x0 = (int)x, y0 = (int)y, x1 = (int)(x + w), y1 = (int)(y + h);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)nga_fb_stage_w) x1 = (int)nga_fb_stage_w;
    if (y1 > (int)nga_fb_stage_h) y1 = (int)nga_fb_stage_h;
    uint32_t ia = 255u - a;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = nga_fb_stage + (uint32_t)py * nga_fb_stage_w;
        for (int px = x0; px < x1; px++) {
            uint32_t dst = row[px];
            uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
            uint32_t nr = (r * a + dr * ia) / 255u;
            uint32_t ng = (g * a + dg * ia) / 255u;
            uint32_t nb = (b * a + db * ia) / 255u;
            row[px] = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
        }
    }
}

#endif /* NGA_FBDEV_RENDER_DONE */
#endif /* NGA_FBDEV_RENDER */
