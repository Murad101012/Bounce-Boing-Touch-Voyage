#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

extern char *DAT_00400134;
extern "C" void *FUN_0005b630(int sysngi);

namespace {

struct Object {
    void *vtable;
    uint32_t references;
    uint32_t id;
};

Object g_input_device;
Object g_display;
Object g_config;
Object g_backbuffer;
int g_display_info[4] = {0, 240, 320, 0};
unsigned char g_fake_renderer[0x4000];
void *g_fake_renderer_vtable[128];


void *noop(void *, void *, void *, void *, void *, void *) {
    return nullptr;
}

void *add_ref(void *self, void *, void *, void *, void *, void *) {
    Object *object = (Object *)self;
    if (object) ++object->references;
    return (void *)(uintptr_t)(object ? object->references : 0);
}

void *release(void *self, void *, void *, void *, void *, void *) {
    Object *object = (Object *)self;
    if (object && object->references) --object->references;
    return nullptr;
}

void *display_create(void *, void *index, void *out, void *, void *, void *) {
    std::fprintf(stderr, "[port] display_create index=%d\n", (int)(intptr_t)index);
    if ((intptr_t)index != 0) return (void *)(intptr_t)-1;
    if (out) *(void **)out = &g_display;
    return nullptr;
}

void *display_config_count(void *, void *, void *, void *, void *, void *) {
    return (void *)(intptr_t)1;
}

void *display_get_config(void *, void *index, void *out, void *, void *, void *) {
    std::fprintf(stderr, "[port] display_get_config index=%d\n", (int)(intptr_t)index);
    if ((intptr_t)index != 0) return (void *)(intptr_t)-1;
    if (out) *(void **)out = &g_config;
    return nullptr;
}

void *display_create_window(void *, void *config, void *out, void *, void *, void *) {
    std::fprintf(stderr, "[port] display_create_window\n");
    (void)config;
    if (out) *(void **)out = &g_backbuffer;
    return nullptr;
}

void *display_window_size(void *, void *width, void *height, void *, void *, void *) {
    if (width) *(int *)width = 240;
    if (height) *(int *)height = 320;
    return nullptr;
}

void *config_get_size(void *, void *out, void *, void *, void *, void *) {
    std::fprintf(stderr, "[port] config_get_size out=%p\n", out);
    if (out) {
        ((int *)out)[0] = 240;
        ((int *)out)[1] = 320;
    }
    return nullptr;
}

void *config_get_format(void *, void *, void *, void *, void *, void *) {
    return (void *)(intptr_t)0x10010;
}

void *input_count(void *, void *, void *, void *, void *, void *) {
    return (void *)(intptr_t)1;
}

void *input_device_status(void *, void *index, void *out, void *, void *, void *) {
    if ((intptr_t)index != 0) return (void *)(intptr_t)-1;
    if (out) *(int *)out = 1;
    return nullptr;
}

void *input_create_device(void *, void *index, void *out, void *, void *, void *) {
    if ((intptr_t)index != 0) return (void *)(intptr_t)-1;
    if (out) *(void **)out = &g_input_device;
    return nullptr;
}

void *keypad_get(void *, void *which, void *key, void *capability,
                 void *, void *) {
    (void)which;
    if (key) *(int *)key = 0;
    if (capability) *(int *)capability = 0;
    return nullptr;
}

void *keypad_map(void *, void *which, void *size, void *, void *, void *) {
    (void)which;
    (void)size;
    return nullptr;
}

void *backbuffer_create(void *, void *window, void *config, void *format,
                        void *count, void *out) {
    std::fprintf(stderr, "[port] backbuffer_create format=%p count=%p\n", format, count);
    (void)window;
    (void)config;
    (void)format;
    (void)count;
    if (out) *(void **)out = &g_backbuffer;
    return nullptr;
}

void *backbuffer_info(void *, void *, void *, void *, void *, void *) {
    return g_display_info;
}

void *telephony_bind(void *, void *status, void *, void *, void *, void *) {
    if (status) std::memset(status, 0, 32);
    return nullptr;
}

void *g_idle_vtable[8] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
};
void *g_app_state_vtable[8] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
};
void *g_input_vtable[8] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&input_count, (void *)&input_device_status,
    (void *)&input_create_device,
};
void *g_input_device_vtable[10] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&noop, (void *)&noop,
};
void *g_text_input_vtable[9] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&noop,
};
void *g_keypad_vtable[10] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&keypad_get, (void *)&noop,
    (void *)&noop, (void *)&keypad_map,
};
void *g_display_manager_vtable[8] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&display_create,
};
void *g_display_vtable[10] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&display_config_count,
    (void *)&display_get_config, (void *)&display_create_window,
    (void *)&display_window_size,
};
void *g_config_vtable[7] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&config_get_size, (void *)&config_get_format,
};
void *g_game_service_vtable[6] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop,
};
void *g_backbuffer_vtable[32] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&backbuffer_info, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
};
void *g_backbuffer_factory_vtable[8] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&backbuffer_create,
};
void *g_telephony_vtable[6] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&telephony_bind,
};
extern Object g_audio_stream;

void *audio_create_stream(void *, void *, void *out_stream, void *, void *, void *) {
    if (out_stream) *(void **)out_stream = &g_audio_stream;
    return nullptr;
}

void *audio_stream_connect(void *, void *, void *, void *, void *, void *) {
    return nullptr;
}

void *audio_stream_info(void *, void *out, void *, void *, void *, void *) {
    if (out) *(int *)out = 0;
    return nullptr;
}

void *g_audio_vtable[16] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&audio_create_stream, (void *)&noop, (void *)&noop,
    (void *)&audio_stream_connect,
};
void *g_audio_stream_vtable[16] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&audio_stream_info, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
};
void *save_open(void *, void *, void *, void *, void *, void *) {
    /* No save file exists yet; report "not found" so the loader keeps
       its defaults instead of dereferencing a missing file object. */
    return (void *)(intptr_t)1;
}

void *save_size(void *, void *out, void *, void *, void *, void *) {
    if (out) *(int *)out = 0;
    return (void *)(intptr_t)1;
}

void *g_save_vtable[12] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&save_open, (void *)&noop,
    (void *)&save_size, (void *)&noop, (void *)&noop, (void *)&noop,
};

void *g_generic_vtable[8] = {
    (void *)&noop, (void *)&add_ref, (void *)&release, (void *)&noop,
    (void *)&noop, (void *)&noop, (void *)&noop, (void *)&noop,
};

Object g_idle = {(void *)g_idle_vtable, 1, 0x101};
Object g_app_state = {(void *)g_app_state_vtable, 1, 0x501};
Object g_input = {(void *)g_input_vtable, 1, 0x601};
Object g_text_input = {(void *)g_text_input_vtable, 1, 0x602};
Object g_keypad = {(void *)g_keypad_vtable, 1, 0x603};
Object g_display_manager = {(void *)g_display_manager_vtable, 1, 0xa01};
Object g_game_service = {(void *)g_game_service_vtable, 1, 0x1000601};
Object g_backbuffer_factory = {(void *)g_backbuffer_factory_vtable, 1, 0x701};
Object g_game_orientation = {(void *)g_generic_vtable, 1, 0x1000631};
Object g_telephony = {(void *)g_telephony_vtable, 1, 0x305};
Object g_save = {(void *)g_save_vtable, 1, 0x1000401};
Object g_audio = {(void *)g_audio_vtable, 1, 0x801};
Object g_audio_stream = {(void *)g_audio_stream_vtable, 1, 0x801};

Object g_other[8];
unsigned int g_other_count = 0;
intptr_t runtime_ms = -1;
struct timespec boot_start;
bool boot_started = false;
intptr_t idle_count = 0;
bool focus_sent = false;

void idle_pump(void *, void *state, void *wakeup, void *, void *, void *) {
    (void)state;
    (void)wakeup;
    ++idle_count;
    if (!focus_sent && DAT_00400134) {
        focus_sent = true;
        if (*(int *)(DAT_00400134 + 0x20)) {
            FUN_0005b630((int)DAT_00400134);
        } else {
            *(unsigned char *)(DAT_00400134 + 0x19) = 1;
        }
    }
    if (runtime_ms < 0) return;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!boot_started) {
        boot_start = now;
        boot_started = true;
        return;
    }
    intptr_t elapsed = (intptr_t)(now.tv_sec - boot_start.tv_sec) * 1000
        + (now.tv_nsec - boot_start.tv_nsec) / 1000000;
    if (elapsed >= runtime_ms) {
        std::fprintf(stderr, "[port] stopping after %ld ms (%ld idle calls)\n",
                     (long)elapsed, (long)idle_count);
        std::_Exit(0);
    }
}

Object *generic_for(uint32_t id) {
    for (unsigned int i = 0; i < g_other_count; ++i) {
        if (g_other[i].id == id) return &g_other[i];
    }
    if (g_other_count >= 8) return nullptr;
    Object *object = &g_other[g_other_count++];
    object->vtable = g_generic_vtable;
    object->references = 1;
    object->id = id;
    return object;
}

void connect_objects() {
    g_idle_vtable[5] = (void *)&idle_pump;
    g_input_device.vtable = g_input_device_vtable;
    g_input_device.references = 1;
    g_input_device.id = 0x601;
    g_display.vtable = g_display_vtable;
    g_display.references = 1;
    g_display.id = 0xa01;
    g_config.vtable = g_config_vtable;
    g_config.references = 1;
    g_config.id = 0xa01;
    for (int i = 0; i < 128; ++i) g_fake_renderer_vtable[i] = (void *)&noop;
    *(void **)g_fake_renderer = g_fake_renderer_vtable;
    g_backbuffer.vtable = g_backbuffer_vtable;
    g_backbuffer.references = 1;
    g_backbuffer.id = 0x701;
}

} // namespace

extern "C" int *FUN_00064dd0(int *out, int text);

extern "C" void FUN_0005a370(void) {
}

extern "C" void *FUN_0005a374(void *out) {
    static const char name[] = "q:\\illegal_path\\see_getDefaultDataPath\\";
    return FUN_00064dd0((int *)out, (int)name);
}

extern "C" void *port_loading_screen_init(void *self, void *value) {
    ((int *)self)[2] = (int)(intptr_t)value;
    *(int *)((char *)self + 0x3c) = -1;
    return self;
}

extern "C" void *port_loading_screen_noop(void *self) {
    return self;
}

extern "C" void *port_attraction_scene_set_app(void *self, void *app) {
    if (self) {
        *(void **)((char *)self + 8) = app;
    }
    return self;
}

extern "C" void *port_renderer_create() {
    return g_fake_renderer;
}

extern "C" {

int libm_ord44(void) {
    return 0;
}

int libm_ord31(void) {
    return 0;
}

int libm_ord146(uint32_t id, void **out) {
    std::fprintf(stderr, "[port] CRuntime::CreateInstance(0x%x)\n", id);
    static bool initialized = false;
    if (!initialized) {
        initialized = true;
        const char *ms = std::getenv("NGA_BOOT_MS");
        if (ms) runtime_ms = std::strtol(ms, nullptr, 0);
        connect_objects();
    }
    if (!out) return -1;
    Object *object = nullptr;
    switch (id) {
    case 0x101: object = &g_idle; break;
    case 0x501: object = &g_app_state; break;
    case 0x601: object = &g_input; break;
    case 0x602: object = &g_text_input; break;
    case 0x603: object = &g_keypad; break;
    case 0xa01: object = &g_display_manager; break;
    case 0x701: object = &g_backbuffer_factory; break;
    case 0x1000601: object = &g_game_service; break;
    case 0x801: object = &g_audio; break;
    case 0x1000401: object = &g_save; break;
    case 0x1000631: object = &g_game_orientation; break;
    case 0x305: object = &g_telephony; break;
    default: object = generic_for(id); break;
    }
    if (!object) return -1;
    *out = object;
    return 0;
}

unsigned long long libm_ord148(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (unsigned long long)now.tv_sec * 1000000ULL
        + (unsigned long long)now.tv_nsec / 1000ULL;
}

char *thunk_EXT_FUN_0000001e(void) {
    return (char *)"Oct 24 2026";
}

uint32_t stack0xffffffe8;

void *libc_ord72(void) {
    return nullptr;
}

void *FUN_00064dc4(void *object) {
    if (object) *(uint32_t *)object = 0xffffffffu;
    return object;
}

extern "C" void port_animation_frame_ctor(void *object) {
    (void)object;
}

extern "C" void *FUN_000d0af4(void *object);

/* The deleting destructor at 0xd0adc: the corpus only has the
 * non-deleting body at 0xd0af4, so provide the wrapper here. */
extern "C" void FUN_000d0adc(void *object) {
    if (!object) return;
    FUN_000d0af4(object);
    std::free(object);
}

}
