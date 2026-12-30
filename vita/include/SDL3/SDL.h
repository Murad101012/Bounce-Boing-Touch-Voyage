#ifndef NGA_VITA_SDL3_SHIM_H
#define NGA_VITA_SDL3_SHIM_H

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/touch.h>
#include <vitaGL.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDL_INIT_VIDEO    0x00000020u
#define SDL_INIT_AUDIO    0x00000010u
#define SDL_INIT_GAMEPAD  0x00002000u
#define SDL_INIT_SENSOR   0x00008000u
#define SDL_INIT_EVENTS   0x00004000u

#define SDL_WINDOW_OPENGL     0x00000002u
#define SDL_WINDOW_RESIZABLE  0x00000020u
#define SDL_WINDOW_FULLSCREEN 0x00000001u
#define SDL_WINDOW_HIGH_PIXEL_DENSITY 0x00002000u

#define SDL_GL_CONTEXT_PROFILE_MASK 1
#define SDL_GL_CONTEXT_PROFILE_ES   2
#define SDL_GL_CONTEXT_PROFILE_CORE 1
#define SDL_GL_CONTEXT_MAJOR_VERSION 2
#define SDL_GL_CONTEXT_MINOR_VERSION 3
#define SDL_GL_DOUBLEBUFFER 4
#define SDL_GL_DEPTH_SIZE   5
#define SDL_GL_STENCIL_SIZE 6
#define SDL_GL_RED_SIZE     7
#define SDL_GL_GREEN_SIZE   8
#define SDL_GL_BLUE_SIZE    9
#define SDL_GL_ALPHA_SIZE   10

#define SDL_AUDIO_S16   0x8010u
#define SDL_BUTTON_LEFT 1
#define SDL_TOUCH_MOUSEID ((uint32_t)-1)
#define SDL_SENSOR_ACCEL 1
#define SDL_ORIENTATION_LANDSCAPE_FLIPPED 2
#define SDL_PIXELFORMAT_RGBA32 1
#define SDL_PIXELFORMAT_ABGR8888 1


typedef uint8_t Uint8;
typedef uint64_t SDL_WindowFlags;
#define SDL_WINDOW_HIDDEN 0x00000008u
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK 0xFFFFFFFFu
#define SDL_SCANCODE_AC_BACK 270
#define SDL_SCANCODE_COUNT 512
static inline void SDL_free(void *p) { (void)p; }
typedef uint32_t SDL_DisplayID;
typedef uint32_t SDL_JoystickID;
typedef uint32_t SDL_SensorID;
typedef uint64_t SDL_FingerID;
typedef int SDL_Scancode;
typedef void *SDL_GLContext;

typedef struct SDL_Window { int w, h; } SDL_Window;
typedef struct SDL_Gamepad { SDL_JoystickID id; } SDL_Gamepad;
typedef struct SDL_Sensor { int dummy; } SDL_Sensor;
typedef struct SDL_Surface { int w, h; } SDL_Surface;
typedef struct SDL_AudioStream SDL_AudioStream;
typedef struct SDL_AudioSpec { uint32_t format; int channels; int freq; } SDL_AudioSpec;

enum {
    SDL_SCANCODE_UNKNOWN = 0,
    SDL_SCANCODE_A = 4, SDL_SCANCODE_B, SDL_SCANCODE_C, SDL_SCANCODE_D,
    SDL_SCANCODE_E, SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H,
    SDL_SCANCODE_I, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L,
    SDL_SCANCODE_M, SDL_SCANCODE_N, SDL_SCANCODE_O, SDL_SCANCODE_P,
    SDL_SCANCODE_Q, SDL_SCANCODE_R, SDL_SCANCODE_S, SDL_SCANCODE_T,
    SDL_SCANCODE_U, SDL_SCANCODE_V, SDL_SCANCODE_W, SDL_SCANCODE_X,
    SDL_SCANCODE_Y, SDL_SCANCODE_Z,
    SDL_SCANCODE_1 = 30, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4,
    SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8,
    SDL_SCANCODE_9, SDL_SCANCODE_0,
    SDL_SCANCODE_RETURN = 40, SDL_SCANCODE_ESCAPE = 41, SDL_SCANCODE_BACKSPACE = 42,
    SDL_SCANCODE_TAB = 43, SDL_SCANCODE_SPACE = 44,
    SDL_SCANCODE_F1 = 58, SDL_SCANCODE_F2, SDL_SCANCODE_F3, SDL_SCANCODE_F4,
    SDL_SCANCODE_F5, SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8,
    SDL_SCANCODE_F9, SDL_SCANCODE_F10, SDL_SCANCODE_F11, SDL_SCANCODE_F12,
    SDL_SCANCODE_RIGHT = 79, SDL_SCANCODE_LEFT = 80,
    SDL_SCANCODE_DOWN = 81, SDL_SCANCODE_UP = 82,
    SDL_SCANCODE_KP_ENTER = 88, SDL_SCANCODE_LSHIFT = 225, SDL_SCANCODE_RSHIFT = 229,
    SDL_SCANCODE_LCTRL = 224, SDL_SCANCODE_RCTRL = 228
};

typedef enum {
    SDL_GAMEPAD_BUTTON_INVALID = -1,
    SDL_GAMEPAD_BUTTON_SOUTH = 0,
    SDL_GAMEPAD_BUTTON_EAST,
    SDL_GAMEPAD_BUTTON_WEST,
    SDL_GAMEPAD_BUTTON_NORTH,
    SDL_GAMEPAD_BUTTON_BACK,
    SDL_GAMEPAD_BUTTON_GUIDE,
    SDL_GAMEPAD_BUTTON_START,
    SDL_GAMEPAD_BUTTON_LEFT_STICK,
    SDL_GAMEPAD_BUTTON_RIGHT_STICK,
    SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
    SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
    SDL_GAMEPAD_BUTTON_DPAD_UP,
    SDL_GAMEPAD_BUTTON_DPAD_DOWN,
    SDL_GAMEPAD_BUTTON_DPAD_LEFT,
    SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
    SDL_GAMEPAD_BUTTON_COUNT
} SDL_GamepadButton;

enum {
    SDL_GAMEPAD_AXIS_LEFTX = 0,
    SDL_GAMEPAD_AXIS_LEFTY,
    SDL_GAMEPAD_AXIS_RIGHTX,
    SDL_GAMEPAD_AXIS_RIGHTY,
    SDL_GAMEPAD_AXIS_LEFT_TRIGGER,
    SDL_GAMEPAD_AXIS_RIGHT_TRIGGER
};

enum {
    SDL_EVENT_QUIT = 0x100,
    SDL_EVENT_WINDOW_RESIZED = 0x206,
    SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED = 0x207,
    SDL_EVENT_KEY_DOWN = 0x300,
    SDL_EVENT_KEY_UP = 0x301,
    SDL_EVENT_MOUSE_BUTTON_DOWN = 0x401,
    SDL_EVENT_MOUSE_BUTTON_UP = 0x402,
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

typedef struct SDL_KeyboardEvent {
    uint32_t type; SDL_Scancode scancode; uint16_t mod; bool repeat;
} SDL_KeyboardEvent;

typedef struct SDL_GamepadButtonEvent {
    uint32_t type; SDL_JoystickID which; uint8_t button; bool down;
} SDL_GamepadButtonEvent;

typedef struct SDL_GamepadAxisEvent {
    uint32_t type; SDL_JoystickID which; uint8_t axis; int16_t value;
} SDL_GamepadAxisEvent;

typedef struct SDL_GamepadDeviceEvent {
    uint32_t type; SDL_JoystickID which;
} SDL_GamepadDeviceEvent;

typedef struct SDL_MouseButtonEvent {
    uint32_t type; uint32_t which; uint8_t button; float x, y;
} SDL_MouseButtonEvent;

typedef struct SDL_TouchFingerEvent {
    uint32_t type; SDL_FingerID fingerID; float x, y, dx, dy, pressure;
} SDL_TouchFingerEvent;

typedef union SDL_Event {
    uint32_t type;
    SDL_KeyboardEvent key;
    SDL_GamepadButtonEvent gbutton;
    SDL_GamepadAxisEvent gaxis;
    SDL_GamepadDeviceEvent gdevice;
    SDL_MouseButtonEvent button;
    SDL_TouchFingerEvent tfinger;
    uint8_t padding[64];
} SDL_Event;

static inline const char *SDL_GetError(void) { return ""; }
static inline bool SDL_Init(uint32_t flags) {
    (void)flags;
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    return true;
}
static inline bool SDL_InitSubSystem(uint32_t flags) { (void)flags; return true; }
static inline void SDL_Quit(void) {}
static inline uint64_t SDL_GetTicksNS(void) { return sceKernelGetProcessTimeWide() * 1000ull; }
static inline uint64_t SDL_GetTicks(void) { return sceKernelGetProcessTimeWide() / 1000ull; }
static inline void bbv_delay_us(uint32_t us) {
#ifdef NGA_PROFILE
    extern void bbv_prof_delay(uint32_t);
    bbv_prof_delay(us);
#else
    sceKernelDelayThread(us);
#endif
}
static inline void SDL_Delay(uint32_t ms) { bbv_delay_us(ms * 1000u); }
static inline void SDL_DelayNS(uint64_t ns) { bbv_delay_us((uint32_t)(ns / 1000ull)); }
static inline void SDL_DelayPrecise(uint64_t ns) { SDL_DelayNS(ns); }

static inline const char *SDL_GetBasePath(void) { return "ux0:data/bounce/"; }
static inline const char *SDL_GetAndroidInternalStoragePath(void) { return "ux0:data/bounce"; }

static inline SDL_Window *SDL_CreateWindow(const char *t, int w, int h, uint64_t flags) {
    (void)t; (void)w; (void)h; (void)flags;
    static SDL_Window win = { 960, 544 };
    return &win;
}
static inline void SDL_DestroyWindow(SDL_Window *w) { (void)w; }
static inline bool SDL_GetWindowSize(SDL_Window *w, int *ow, int *oh) { (void)w; if (ow) *ow = 960; if (oh) *oh = 544; return true; }
static inline bool SDL_GetWindowSizeInPixels(SDL_Window *w, int *ow, int *oh) { (void)w; if (ow) *ow = 960; if (oh) *oh = 544; return true; }
static inline bool SDL_SetWindowSize(SDL_Window *w, int nw, int nh) { (void)w; (void)nw; (void)nh; return true; }
static inline bool SDL_SetWindowFullscreen(SDL_Window *w, bool fs) { (void)w; (void)fs; return true; }
static inline bool SDL_SetWindowTitle(SDL_Window *w, const char *t) { (void)w; (void)t; return true; }
static inline bool SDL_SetWindowIcon(SDL_Window *w, SDL_Surface *s) { (void)w; (void)s; return true; }
static inline bool SDL_SyncWindow(SDL_Window *w) { (void)w; return true; }
static inline SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *w) { (void)w; return 1; }
static inline int SDL_GetCurrentDisplayOrientation(SDL_DisplayID id) { (void)id; return 0; }
static inline SDL_Surface *SDL_CreateSurfaceFrom(int w, int h, int f, void *p, int pitch) { (void)w;(void)h;(void)f;(void)p;(void)pitch; return NULL; }
static inline void SDL_DestroySurface(SDL_Surface *s) { (void)s; }

static inline bool SDL_GL_SetAttribute(int attr, int val) { (void)attr; (void)val; return true; }
SDL_GLContext SDL_GL_CreateContext(SDL_Window *w);
static inline bool SDL_GL_MakeCurrent(SDL_Window *w, SDL_GLContext ctx) { (void)w; (void)ctx; return true; }
static inline bool SDL_GL_SetSwapInterval(int i) { vglWaitVblankStart(i != 0); return true; }
static inline void SDL_GL_SwapWindow(SDL_Window *w) { (void)w; vglSwapBuffers(GL_FALSE); }
static inline void SDL_GL_DestroyContext(SDL_GLContext ctx) { (void)ctx; }
static inline void *SDL_GL_GetProcAddress(const char *proc) { (void)proc; return NULL; }

SDL_AudioStream *SDL_OpenAudioDeviceStream(uint32_t dev, const SDL_AudioSpec *spec, void *cb, void *ud);
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *s);
bool SDL_PauseAudioStreamDevice(SDL_AudioStream *s);
int SDL_GetAudioStreamQueued(SDL_AudioStream *s);
bool SDL_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len);

static inline SDL_SensorID *SDL_GetSensors(int *n) { if (n) *n = 0; return NULL; }
static inline int SDL_GetSensorTypeForID(SDL_SensorID id) { (void)id; return 0; }
static inline SDL_Sensor *SDL_OpenSensor(SDL_SensorID id) { (void)id; return NULL; }
static inline void SDL_UpdateSensors(void) {}
static inline bool SDL_GetSensorData(SDL_Sensor *s, float *d, int n) { (void)s; (void)d; (void)n; return false; }

static inline SDL_JoystickID *SDL_GetGamepads(int *n) {
    static SDL_JoystickID id = 1;
    if (n) *n = 1;
    return &id;
}
static inline SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) {
    static SDL_Gamepad gp = { 1 };
    gp.id = id;
    return &gp;
}
static inline void SDL_CloseGamepad(SDL_Gamepad *gp) { (void)gp; }
static inline SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *gp) { return gp ? gp->id : 0; }
static inline const char *SDL_GetGamepadName(SDL_Gamepad *gp) { (void)gp; return "PS Vita"; }
static inline const char *SDL_GetScancodeName(SDL_Scancode sc) { (void)sc; return "?"; }

static inline bool SDL_PollEvent(SDL_Event *out) {
    static SDL_Event q[64];
    static int qh = 0, qt = 0;
    static uint32_t prev_btn = 0;
    static int16_t prev_lx = 0, prev_ly = 0, prev_rx = 0;
    static SceTouchData previous;
    static bool sampled;
    static int added = 0;

    if (qh == qt) {
        /* A moving finger must not keep the caller's while(PollEvent) alive. */
        if (sampled) { sampled = false; return false; }
        sampled = true;
        qh = qt = 0;
        if (!added) {
            added = 1;
            q[qt].type = SDL_EVENT_GAMEPAD_ADDED;
            q[qt].gdevice.which = 1;
            qt++;
        }
        SceCtrlData pad;
        memset(&pad, 0, sizeof(pad));
        if (sceCtrlPeekBufferPositive(0, &pad, 1) > 0) {
#ifdef NGA_PROFILE
            extern void bbv_prof_request(void);
            static bool profile_chord, profile_select;
            const uint32_t chord = SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER | SCE_CTRL_SELECT;
            bool pressed = (pad.buttons & chord) == chord;
            if (pressed && !profile_chord) { bbv_prof_request(); profile_select=true; }
            profile_chord = pressed;
            if (!(pad.buttons & SCE_CTRL_SELECT)) profile_select=false;
            if (profile_select) pad.buttons &= ~SCE_CTRL_SELECT;
#endif
            struct { uint32_t v; uint8_t s; } map[] = {
                { SCE_CTRL_CROSS,    SDL_GAMEPAD_BUTTON_SOUTH },
                { SCE_CTRL_CIRCLE,   SDL_GAMEPAD_BUTTON_EAST },
                { SCE_CTRL_SQUARE,   SDL_GAMEPAD_BUTTON_WEST },
                { SCE_CTRL_TRIANGLE, SDL_GAMEPAD_BUTTON_NORTH },
                { SCE_CTRL_LTRIGGER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER },
                { SCE_CTRL_RTRIGGER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER },
                { SCE_CTRL_START,    SDL_GAMEPAD_BUTTON_START },
                { SCE_CTRL_SELECT,   SDL_GAMEPAD_BUTTON_BACK },
                { SCE_CTRL_UP,       SDL_GAMEPAD_BUTTON_DPAD_UP },
                { SCE_CTRL_DOWN,     SDL_GAMEPAD_BUTTON_DPAD_DOWN },
                { SCE_CTRL_LEFT,     SDL_GAMEPAD_BUTTON_DPAD_LEFT },
                { SCE_CTRL_RIGHT,    SDL_GAMEPAD_BUTTON_DPAD_RIGHT },
            };
            for (unsigned i = 0; i < sizeof(map)/sizeof(map[0]) && qt < 60; i++) {
                int was = (prev_btn & map[i].v) != 0;
                int now = (pad.buttons & map[i].v) != 0;
                if (was != now) {
                    q[qt].type = now ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
                    q[qt].gbutton.which = 1;
                    q[qt].gbutton.button = map[i].s;
                    q[qt].gbutton.down = now ? true : false;
                    qt++;
                }
            }
            prev_btn = pad.buttons;

            int16_t lx = (int16_t)(((int)pad.lx - 128) * 256);
            int16_t ly = (int16_t)(((int)pad.ly - 128) * 256);
            int16_t rx = (int16_t)(((int)pad.rx - 128) * 256);
            if (lx != prev_lx && qt < 60) {
                q[qt].type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
                q[qt].gaxis.which = 1; q[qt].gaxis.axis = SDL_GAMEPAD_AXIS_LEFTX; q[qt].gaxis.value = lx;
                qt++; prev_lx = lx;
            }
            if (ly != prev_ly && qt < 60) {
                q[qt].type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
                q[qt].gaxis.which = 1; q[qt].gaxis.axis = SDL_GAMEPAD_AXIS_LEFTY; q[qt].gaxis.value = ly;
                qt++; prev_ly = ly;
            }
            if (rx != prev_rx && qt < 60) {
                q[qt].type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
                q[qt].gaxis.which = 1; q[qt].gaxis.axis = SDL_GAMEPAD_AXIS_RIGHTX; q[qt].gaxis.value = rx;
                qt++; prev_rx = rx;
            }
        }

        SceTouchData td;
        memset(&td, 0, sizeof(td));
        if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1) > 0) {
            /* Emit releases first. The controller may reorder IDs between reads. */
            for (unsigned pass = 0; pass < 2; pass++) {
                const SceTouchData *from = pass ? &td : &previous;
                const SceTouchData *other = pass ? &previous : &td;
                for (unsigned i = 0; i < from->reportNum && i < SCE_TOUCH_MAX_REPORT; ++i) {
                    const SceTouchReport *point = &from->report[i], *match = NULL;
                    for (unsigned j = 0; j < other->reportNum && j < SCE_TOUCH_MAX_REPORT; ++j) {
                        if (point->id == other->report[j].id) { match = &other->report[j]; break; }
                    }
                    if (match && (!pass || (match->x == point->x && match->y == point->y))) continue;
                    SDL_TouchFingerEvent e = {0};
                    e.type = !pass ? SDL_EVENT_FINGER_UP :
                             (match ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_FINGER_DOWN);
                    e.fingerID = (SDL_FingerID)point->id + 1;
                    e.x = point->x / 1920.0f;
                    e.y = point->y / 1088.0f;
                    if (match) {
                        e.dx = (point->x - match->x) / 1920.0f;
                        e.dy = (point->y - match->y) / 1088.0f;
                    }
                    q[qt++].tfinger = e;
                }
            }
            previous = td;
        }
    }

    if (qh < qt) {
        *out = q[qh++];
        return true;
    }
    sampled = false;
    return false;
}

#ifdef __cplusplus
}
#endif

#endif
