/* A small host for the code armlift generates. It maps the E32 text and
 * data at their original addresses, patches each import slot to a synthetic
 * trampoline, and runs a chosen entry until the code asks the host for
 * something. This is the P1 smoke harness, not the game runtime yet. */

#include "recomp.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <math.h>

#define PAGE_SHIFT 12
#define PAGE_SIZE (1u << PAGE_SHIFT)
#define PAGE_COUNT (1u << 20)
#define STUB_BASE 0x70000000u
#define STUB_STRIDE 8u
#define STACK_BASE 0x10000000u
#define STACK_SIZE 0x00100000u
#define RETURN_SENTINEL 0xFFFFFFF0u
#define MAX_IMPORTS 4096
#define HLE_OBJECT_BASE 0x50000000u
#define HLE_VTABLE_BASE 0x50010000u
#define HLE_CALL_BASE 0x71000000u
#define HLE_CALL_STRIDE 8u
#define HLE_OBJECT_STRIDE 0x20u
#define HLE_VTABLE_STRIDE 0x80u
#define HLE_MAX_OBJECTS 24
#define HLE_MAX_CALLS 64
#define HEAP_BASE 0x20000000u
#define HEAP_SIZE 0x04000000u

typedef struct {
    uint32_t address;
    char dll[48];
    uint32_t ordinal;
} ImportInfo;

typedef struct {
    uint32_t code_base;
    uint32_t data_base;
    uint32_t bss_size;
    uint32_t entry;
    uint8_t *text;
    size_t text_size;
    uint8_t *data;
    size_t data_size;
    ImportInfo imports[MAX_IMPORTS];
    size_t import_count;
    int current_import;
    int trace_imports;
    int stop_on_import;
    int stop_after;
    int hle_count;
    int dump_stack;
    int hle;
    uint32_t objects[HLE_MAX_OBJECTS];
    uint32_t object_ids[HLE_MAX_OBJECTS];
    size_t object_count;
    uint32_t heap_next;
} Harness;

enum {
    CALL_NOOP,
    CALL_ADD_REF,
    CALL_RELEASE,
    CALL_IDLE_PUMP,
    CALL_INPUT_COUNT,
    CALL_INPUT_STATUS,
    CALL_INPUT_CREATE_DEVICE,
    CALL_KEYPAD_GET,
    CALL_KEYPAD_MAP,
    CALL_DISPLAY_CREATE,
    CALL_CONFIG_COUNT,
    CALL_CONFIG_GET,
    CALL_CONFIG_SIZE,
    CALL_CONFIG_FORMAT,
    CALL_WINDOW_CREATE,
    CALL_WINDOW_SIZE,
    CALL_BACKBUFFER_CREATE,
    CALL_BACKBUFFER_INFO,
    CALL_TELEPHONY_BIND,
    CALL_SAVE_OPEN,
    CALL_SAVE_SIZE,
    CALL_AUDIO_CREATE_STREAM,
    CALL_AUDIO_INFO,
    CALL_RENDERER_CREATE,
    CALL_RENDERER_METHOD,
    CALL_PLUGIN_SIZE = 30,
    CALL_PLUGIN_OPEN,
    CALL_PLUGIN_FILE_READ,
    CALL_PLUGIN_FILE_READ_STREAM,
    CALL_PLUGIN_FILE_STATUS,
    CALL_PLUGIN_FILE_SEEK,
    CALL_PLUGIN_FILE_CLOSE,
    CALL_PLUGIN_FILE_SIZE,
    CALL_BACKBUFFER_GET_SIZE,
    CALL_BACKBUFFER_GET_FORMAT,
    CALL_BACKBUFFER_GET_PIXELS,
};

extern const Entry recomp_entries[];
extern const uint32_t recomp_entry_count;

static uint8_t *read_pages[PAGE_COUNT];
static uint8_t *write_pages[PAGE_COUNT];

static uint32_t guest_read32(uint32_t address);
static uint32_t hle_alloc(Harness *harness, uint32_t size);
static Context *active_context;
static void fail(const char *what, uint32_t address) {
    fprintf(stderr, "harness: %s at 0x%08X\n", what, address);
    exit(1);
}

static uint8_t *page_for(uint32_t address, int write) {
    uint8_t **pages = write ? write_pages : read_pages;
    uint8_t *page = pages[address >> PAGE_SHIFT];
    if (!page) {
        if (active_context) {
            fprintf(stderr, "fault pc=0x%08X lr=0x%08X\n", active_context->r[15], active_context->r[14]);
            for (int i = 0; i < 14; i += 2) fprintf(stderr, "  r%d=0x%08X r%d=0x%08X\n", i, active_context->r[i], i + 1, active_context->r[i + 1]);
        }
        fail(write ? "write to unmapped memory" : "read from unmapped memory", address);
    }
    return page;
}

static void map_region(uint32_t base, const void *bytes, size_t size) {
    uint32_t first = base >> PAGE_SHIFT;
    uint32_t last = (base + (uint32_t)size - 1) >> PAGE_SHIFT;
    for (uint32_t page = first; page <= last; page++) {
        if (!read_pages[page]) {
            uint8_t *fresh = calloc(PAGE_SIZE, 1);
            if (!fresh) fail("out of memory", base);
            read_pages[page] = fresh;
            write_pages[page] = fresh;
        }
    }
    if (size && bytes) {
        for (size_t i = 0; i < size; i++) {
            uint32_t address = base + (uint32_t)i;
            page_for(address, 1)[address & (PAGE_SIZE - 1)] = ((const uint8_t *)bytes)[i];
        }
    }
}

static uint32_t guest_read32(uint32_t address) {
    uint32_t value = 0;
    for (int i = 0; i < 4; i++) value |= (uint32_t)page_for(address + i, 0)[(address + i) & (PAGE_SIZE - 1)] << (8 * i);
    return value;
}

static void guest_write32(uint32_t address, uint32_t value) {
    for (int i = 0; i < 4; i++) page_for(address + i, 1)[(address + i) & (PAGE_SIZE - 1)] = (uint8_t)(value >> (8 * i));
}

static uint8_t host_read8(Context *ctx, uint32_t address) {
    (void)ctx;
    return page_for(address, 0)[address & (PAGE_SIZE - 1)];
}

static uint16_t host_read16(Context *ctx, uint32_t address) {
    (void)ctx;
    uint16_t value = 0;
    for (int i = 0; i < 2; i++) value |= (uint16_t)page_for(address + i, 0)[(address + i) & (PAGE_SIZE - 1)] << (8 * i);
    return value;
}

static uint32_t host_read32(Context *ctx, uint32_t address) {
    (void)ctx;
    return guest_read32(address);
}

static void host_write8(Context *ctx, uint32_t address, uint8_t value) {
    (void)ctx;
    page_for(address, 1)[address & (PAGE_SIZE - 1)] = value;
}

static void host_write16(Context *ctx, uint32_t address, uint16_t value) {
    (void)ctx;
    for (int i = 0; i < 2; i++) page_for(address + i, 1)[(address + i) & (PAGE_SIZE - 1)] = (uint8_t)(value >> (8 * i));
}

static void host_write32(Context *ctx, uint32_t address, uint32_t value) {
    (void)ctx;
    guest_write32(address, value);
}


static void import_return(Context *ctx);
static void hle_call_guest(Context *ctx, uint32_t fn, uint32_t arg);
static uint32_t hle_input_device;
static uint32_t hle_display;
static uint32_t hle_config;
static uint32_t hle_backbuffer;
static uint32_t hle_audio_stream;
static uint32_t hle_display_info;
static uint32_t hle_plugin_wrapper;
static uint32_t hle_plugin_file;
static uint8_t *hle_plugin_data;
static uint32_t hle_plugin_size;
static uint32_t hle_plugin_pos;
static uint64_t hle_time_us;

static uint32_t make_hle_object(Harness *harness, uint32_t id, const int *slots, size_t count) {
    if (harness->object_count >= HLE_MAX_OBJECTS) fail("too many HLE objects", id);
    size_t index = harness->object_count++;
    uint32_t object = HLE_OBJECT_BASE + (uint32_t)index * HLE_OBJECT_STRIDE;
    uint32_t vtable = HLE_VTABLE_BASE + (uint32_t)index * HLE_VTABLE_STRIDE;
    for (size_t i = 0; i < 32; i++) {
        int call = i < count ? slots[i] : CALL_NOOP;
        guest_write32(vtable + (uint32_t)i * 4, HLE_CALL_BASE + (uint32_t)call * HLE_CALL_STRIDE);
    }
    guest_write32(object, vtable);
    guest_write32(object + 4, 1);
    guest_write32(object + 8, id);
    harness->objects[index] = object;
    harness->object_ids[index] = id;
    if (getenv("HLE_OBJECT_TRACE")) fprintf(stderr, "object 0x%08X id=0x%X slots=%zu lr=0x%08X\n", object, id, count, active_context ? active_context->r[14] : 0);
    return object;
}

static uint32_t object_for_id(Harness *harness, uint32_t id) {
    for (size_t i = 0; i < harness->object_count; i++) {
        if (harness->object_ids[i] == id) return harness->objects[i];
    }
    static const int generic[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE };
    return make_hle_object(harness, id, generic, sizeof(generic) / sizeof(generic[0]));
}

uint32_t hle_plugin_object(void) {
    return hle_plugin_wrapper;
}

static void hle_init(Harness *harness) {
    static const int idle[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_IDLE_PUMP };
    static const int simple[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE };
    static const int input[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_INPUT_COUNT, CALL_INPUT_STATUS, CALL_INPUT_CREATE_DEVICE };
    static const int keypad[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_KEYPAD_GET, CALL_NOOP, CALL_NOOP, CALL_KEYPAD_MAP };
    static const int display_manager[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_DISPLAY_CREATE };
    static const int display[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_CONFIG_COUNT, CALL_CONFIG_GET, CALL_WINDOW_CREATE, CALL_WINDOW_SIZE };
    static const int config[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_CONFIG_SIZE, CALL_CONFIG_FORMAT };
    static const int backbuffer_factory[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_BACKBUFFER_CREATE };
    static const int backbuffer[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_BACKBUFFER_GET_SIZE, CALL_BACKBUFFER_GET_FORMAT, CALL_NOOP, CALL_BACKBUFFER_GET_PIXELS, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_BACKBUFFER_INFO };
    static const int telephony[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_TELEPHONY_BIND };
    static const int save[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_SAVE_OPEN, CALL_NOOP, CALL_SAVE_SIZE };
    static const int audio[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_AUDIO_CREATE_STREAM };
    static const int audio_stream[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_AUDIO_INFO };
#define OBJECT(id, slots) make_hle_object(harness, id, slots, sizeof(slots) / sizeof(slots[0]))
    OBJECT(0x101, idle);
    OBJECT(0x501, simple);
    OBJECT(0x601, input);
    OBJECT(0x602, simple);
    OBJECT(0x603, keypad);
    OBJECT(0xa01, display_manager);
    OBJECT(0x701, backbuffer_factory);
    OBJECT(0x1000601, simple);
    OBJECT(0x1000631, simple);
    OBJECT(0x305, telephony);
    OBJECT(0x1000401, save);
    OBJECT(0x801, audio);
    hle_input_device = OBJECT(0x601, simple);
    hle_display = OBJECT(0xa01, display);
    hle_config = OBJECT(0xa01, config);
    hle_backbuffer = OBJECT(0x701, backbuffer);
    hle_audio_stream = OBJECT(0x801, audio_stream);
    hle_display_info = HLE_OBJECT_BASE + 0x3000;
    guest_write32(hle_display_info, 0);
    guest_write32(hle_display_info + 4, 240);
    guest_write32(hle_display_info + 8, 320);
    guest_write32(hle_display_info + 12, 0);
    static const int plugin_fs[21] = {
        CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_PLUGIN_SIZE, CALL_NOOP, CALL_NOOP, CALL_PLUGIN_OPEN,
    };
    static const int plugin_file_slots[21] = {
        CALL_NOOP, CALL_PLUGIN_FILE_CLOSE, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_PLUGIN_FILE_STATUS, CALL_PLUGIN_FILE_SEEK, CALL_NOOP,
        CALL_PLUGIN_FILE_READ_STREAM, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_PLUGIN_FILE_READ, CALL_NOOP, CALL_PLUGIN_FILE_CLOSE,
        CALL_NOOP, CALL_NOOP, CALL_PLUGIN_FILE_SIZE, CALL_PLUGIN_FILE_CLOSE,
    };
    hle_plugin_wrapper = make_hle_object(harness, 0x1000301, plugin_fs, 21);
    hle_plugin_file = make_hle_object(harness, 0x1000302, plugin_file_slots, 21);
#undef OBJECT
}

static void call_noop(Context *ctx) { ctx->r[0] = 0; }
static void call_add_ref(Context *ctx) {
    uint32_t self = ctx->r[0];
    uint32_t refs = self ? guest_read32(self + 4) + 1 : 0;
    if (self) guest_write32(self + 4, refs);
    ctx->r[0] = refs;
}
static void call_release(Context *ctx) {
    uint32_t self = ctx->r[0];
    if (self) {
        uint32_t refs = guest_read32(self + 4);
        if (refs) guest_write32(self + 4, refs - 1);
    }
    ctx->r[0] = 0;
}
static void call_idle_pump(Context *ctx) {
    uint32_t sys = ctx->r[10];
    if (sys && host_read8(ctx, sys + 0x18) != 0 && host_read8(ctx, sys + 0x19) == 0) {
        if (guest_read32(sys + 0x20)) {
            if (getenv("HLE_TRACE")) fprintf(stderr, "focus gained sys=0x%08X app=0x%08X\n", sys, guest_read32(sys + 0x20));
            hle_call_guest(ctx, 0x0005B630u, sys);
        }
        if (host_read8(ctx, sys + 0x19) == 0) host_write8(ctx, sys + 0x19, 1);
    }
    ctx->r[0] = 0;
}
static void call_input_count(Context *ctx) { ctx->r[0] = 1; }
static void call_input_status(Context *ctx) {
    if (ctx->r[1] == 0 && ctx->r[2]) guest_write32(ctx->r[2], 1);
    ctx->r[0] = ctx->r[1] == 0 ? 0 : 0xffffffffu;
}
static void call_input_create_device(Context *ctx) {
    if (ctx->r[1] == 0 && ctx->r[2]) guest_write32(ctx->r[2], hle_input_device);
    ctx->r[0] = ctx->r[1] == 0 ? 0 : 0xffffffffu;
}
static void call_keypad_get(Context *ctx) {
    if (ctx->r[2]) guest_write32(ctx->r[2], 0);
    if (ctx->r[3]) guest_write32(ctx->r[3], 0);
    ctx->r[0] = 0;
}
static void call_keypad_map(Context *ctx) { ctx->r[0] = 0; }
static void call_display_create(Context *ctx) {
    if (ctx->r[1] == 0 && ctx->r[2]) guest_write32(ctx->r[2], hle_display);
    ctx->r[0] = ctx->r[1] == 0 ? 0 : 0xffffffffu;
}
static void call_config_count(Context *ctx) { ctx->r[0] = 1; }
static void call_config_get(Context *ctx) {
    if (ctx->r[1] == 0 && ctx->r[2]) guest_write32(ctx->r[2], hle_config);
    ctx->r[0] = ctx->r[1] == 0 ? 0 : 0xffffffffu;
}
static void call_config_size(Context *ctx) {
    if (ctx->r[0]) { guest_write32(ctx->r[0], 240); guest_write32(ctx->r[0] + 4, 320); }
    ctx->r[0] = 0;
}
static void call_config_format(Context *ctx) { ctx->r[0] = 0x10010; }
static void call_window_create(Context *ctx) {
    if (ctx->r[2]) guest_write32(ctx->r[2], hle_backbuffer);
    ctx->r[0] = 0;
}
static void call_window_size(Context *ctx) {
    if (ctx->r[1]) guest_write32(ctx->r[1], 240);
    if (ctx->r[2]) guest_write32(ctx->r[2], 320);
    ctx->r[0] = 0;
}
static void call_backbuffer_create(Context *ctx) {
    uint32_t out = guest_read32(ctx->r[13] + 4);
    if (out) guest_write32(out, hle_backbuffer);
    ctx->r[0] = 0;
}
static void call_backbuffer_info(Context *ctx) { ctx->r[0] = hle_display_info; }
/* Backbuffer slot +0x14 (index 5): size query. Called as method(outptr,
   backbuffer) from FUN_000BC2F0/FUN_000BC520; fills width/height. Without
   it the N3D dims came from uninitialized stack. */
static void call_backbuffer_get_size(Context *ctx) {
    if (ctx->r[0]) { guest_write32(ctx->r[0], 240); guest_write32(ctx->r[0] + 4, 320); }
    ctx->r[0] = 0;
}
/* Backbuffer slot +0x18 (index 6): pixel format query. FUN_000BC2F0 accepts
   0x4010/0x8010/0x10010/0x40020; 0x10010 matches our config format
   (RGB565). A 0 here took the failure path, so the N3D pixel buffers were
   never allocated or bound (N3D_Context+0x38 stayed NULL). */
static void call_backbuffer_get_format(Context *ctx) { ctx->r[0] = 0x10010; }
/* Backbuffer slot +0x20 (index 8): pixel pointer query. FUN_000BC43C stores
   the result in wrapper+0x14, later copied to N3D_Context+0x38 (the 2D blit
   destination). A 0 here faulted the first draw at FUN_0003D22C. One
   persistent 240x320x2 buffer; P4 replaces it with a presentable surface. */
static uint32_t hle_framebuffer;
static void call_backbuffer_get_pixels(Context *ctx) {
    if (!hle_framebuffer) hle_framebuffer = hle_alloc((Harness *)ctx->user, 240u * 320u * 2u);
    ctx->r[0] = hle_framebuffer;
}
/* Dev-only framebuffer dump (NGA_DUMP_FB=N: write tmp/fb-N.png on entry
   to the Nth 2D blit, so blits 1..N-1 are complete in the buffer).
   Observational only: reads guest pixels, writes a file,
   changes no guest state. Not part of the shipped port; P4 owns the real
   present path. Minimal dependency-free PNG writer (8-bit RGB, stored
   deflate blocks). */
static uint32_t fb_crc_table[256];
static int fb_crc_ready;
static void fb_crc_init(void) {
    if (fb_crc_ready) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        fb_crc_table[i] = c;
    }
    fb_crc_ready = 1;
}
static void fb_put32(FILE *f, uint32_t v) {
    fputc((v >> 24) & 0xFF, f); fputc((v >> 16) & 0xFF, f);
    fputc((v >> 8) & 0xFF, f); fputc(v & 0xFF, f);
}
static void fb_chunk(FILE *f, const char *type, const uint8_t *data, size_t len) {
    fb_crc_init();
    fb_put32(f, (uint32_t)len);
    fwrite(type, 1, 4, f);
    if (len) fwrite(data, 1, len, f);
    uint8_t hdr[4] = { (uint8_t)type[0], (uint8_t)type[1], (uint8_t)type[2], (uint8_t)type[3] };
    uint32_t c = 0xFFFFFFFFu;
    for (int i = 0; i < 4; i++) c = fb_crc_table[(c ^ hdr[i]) & 0xFF] ^ (c >> 8);
    for (size_t i = 0; i < len; i++) c = fb_crc_table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    fb_put32(f, c ^ 0xFFFFFFFFu);
}
static void dump_framebuffer_png_to(Context *ctx, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "fb dump: cannot open %s\n", path); return; }
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13] = { 0, 0, 0, 0xF0, 0, 0, 0x01, 0x40, 8, 2, 0, 0, 0 };
    fb_chunk(f, "IHDR", ihdr, 13);
    /* zlib stream: header + stored blocks (max 65535 bytes each) + adler32. */
    uint8_t zhead[2] = { 0x78, 0x01 };
    size_t stride = 240u * 3u + 1u;
    size_t raw = stride * 320u;
    size_t nblocks = (raw + 65535 - 1) / 65535;
    size_t zlen = 2 + nblocks * 5 + raw + 4;
    uint8_t *rawbuf = malloc(raw);
    uint8_t *z = malloc(zlen);
    if (!rawbuf || !z) { free(rawbuf); free(z); fclose(f); return; }
    for (int y = 0; y < 320; y++) {
        rawbuf[y * stride] = 0;
        for (int x = 0; x < 240; x++) {
            uint32_t px = hle_framebuffer + (uint32_t)(y * 240 + x) * 2u;
            uint16_t v = (uint16_t)(host_read8(ctx, px) | (host_read8(ctx, px + 1) << 8));
            uint8_t r5 = (v >> 11) & 0x1F, g6 = (v >> 5) & 0x3F, b5 = v & 0x1F;
            rawbuf[y * stride + 1 + x * 3] = (r5 << 3) | (r5 >> 2);
            rawbuf[y * stride + 1 + x * 3 + 1] = (g6 << 2) | (g6 >> 4);
            rawbuf[y * stride + 1 + x * 3 + 2] = (b5 << 3) | (b5 >> 2);
        }
    }
    z[0] = zhead[0]; z[1] = zhead[1];
    size_t at = 2, done = 0;
    uint32_t s1 = 1, s2 = 0;
    while (done < raw) {
        size_t take = raw - done < 65535 ? raw - done : 65535;
        int last = (done + take == raw);
        z[at++] = last ? 1 : 0;
        z[at++] = (uint8_t)(take & 0xFF); z[at++] = (uint8_t)((take >> 8) & 0xFF);
        z[at++] = (uint8_t)(~take & 0xFF); z[at++] = (uint8_t)((~take >> 8) & 0xFF);
        for (size_t i = 0; i < take; i++) {
            uint8_t b = rawbuf[done + i];
            z[at++] = b;
            s1 = (s1 + b) % 65521u; s2 = (s2 + s1) % 65521u;
        }
        done += take;
    }
    free(rawbuf);
    z[at++] = (s2 >> 8) & 0xFF; z[at++] = s2 & 0xFF;
    z[at++] = (s1 >> 8) & 0xFF; z[at++] = s1 & 0xFF;
    fb_chunk(f, "IDAT", z, at);
    free(z);
    fb_chunk(f, "IEND", NULL, 0);
    fclose(f);
    fprintf(stderr, "fb dump: %s\n", path);
}
static void dump_framebuffer_png(Context *ctx, int frame_no) {
    char path[64];
    snprintf(path, sizeof(path), "tmp/fb-%d.png", frame_no);
    dump_framebuffer_png_to(ctx, path);
}
static void call_telephony_bind(Context *ctx) {
    if (ctx->r[1]) for (int i = 0; i < 32; i++) host_write8(ctx, ctx->r[1] + (uint32_t)i, 0);
    ctx->r[0] = 0;
}
static void call_save_open(Context *ctx) { ctx->r[0] = 1; }
static void call_save_size(Context *ctx) { ctx->r[0] = 0; }
static void call_audio_create_stream(Context *ctx) {
    if (ctx->r[2]) guest_write32(ctx->r[2], hle_audio_stream);
    ctx->r[0] = 0;
}
static void call_audio_info(Context *ctx) { if (ctx->r[0]) guest_write32(ctx->r[0], 0); ctx->r[0] = 0; }

static void call_renderer_method(Context *ctx) {
    if (getenv("HLE_RENDERER_TRACE")) fprintf(stderr, "renderer method r0=0x%08X lr=0x%08X\n", ctx->r[0], ctx->r[14]);
    const char *ret = getenv("HLE_RENDERER_METHOD_RET");
    const char *out = getenv("HLE_RENDERER_METHOD_OUT");
    if (out) {
        int idx = (int)strtol(out, NULL, 0);
        uint32_t val = getenv("HLE_RENDERER_METHOD_VAL") ? (uint32_t)strtoul(getenv("HLE_RENDERER_METHOD_VAL"), NULL, 0) : 0x500002A0;
        if (idx >= 0 && idx < 16 && ctx->r[idx]) guest_write32(ctx->r[idx], val);
    }
    ctx->r[0] = ret ? (uint32_t)strtoul(ret, NULL, 0) : 0x20;
}

static void call_renderer_method6(Context *ctx) {
    if (getenv("HLE_RENDERER_TRACE")) fprintf(stderr, "renderer method6 r0=0x%08X lr=0x%08X\n", ctx->r[0], ctx->r[14]);
    const char *ret = getenv("HLE_METHOD6_RET");
    const char *out = getenv("HLE_METHOD6_OUT");
    if (out) {
        int idx = (int)strtol(out, NULL, 0);
        uint32_t val = getenv("HLE_METHOD6_VAL") ? (uint32_t)strtoul(getenv("HLE_METHOD6_VAL"), NULL, 0) : 0x500002A0;
        if (idx >= 0 && idx < 16 && ctx->r[idx]) guest_write32(ctx->r[idx], val);
    }
    ctx->r[0] = ret ? (uint32_t)strtoul(ret, NULL, 0) : 0x20;
}

static void call_renderer_create(Context *ctx) {
    static const int renderer[] = {
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
    };
    uint32_t object = make_hle_object((Harness *)ctx->user, 0x9001, renderer, 32);
    if (ctx->r[0] == 0x1000301u) {
        if (ctx->r[1]) guest_write32(ctx->r[1], object);
        ctx->r[0] = 0;
    } else {
        ctx->r[0] = object;
    }
}

static void hle_call_guest(Context *ctx, uint32_t fn, uint32_t arg) {
    if (!fn) return;
    uint32_t saved[16];
    memcpy(saved, ctx->r, sizeof(saved));
    uint8_t n = ctx->n, z = ctx->z, c = ctx->c, v = ctx->v, thumb = ctx->thumb, exit = (uint8_t)ctx->exit;
    int32_t budget = ctx->budget;
    ctx->r[0] = arg;
    ctx->r[14] = RETURN_SENTINEL;
    ctx->r[15] = fn & ~1u;
    ctx->thumb = (uint8_t)(fn & 1);
    Code code = ctx->host->lookup(ctx, fn | (fn & 1));
    int32_t before = ctx->budget;
    if (code) code(ctx);
    if (getenv("HLE_CTOR_TRACE")) fprintf(stderr, "ctor fn=0x%08X budget %d -> %d\n", fn, before, ctx->budget);
    if (ctx->exit != EXIT_NONE && getenv("HLE_THREAD_TRACE"))
        fprintf(stderr, "guest-call fn=0x%08X exit=%u r15=0x%08X budget %d -> %d\n", fn, ctx->exit, ctx->r[15], before, ctx->budget);
    memcpy(ctx->r, saved, sizeof(saved));
    ctx->n = n; ctx->z = z; ctx->c = c; ctx->v = v;
    ctx->thumb = thumb; ctx->exit = exit; ctx->budget = budget;
}

static int hle_current;

static uint32_t read_guest_path(Context *ctx, uint32_t address, char *out, size_t cap) {
    if (!cap) return 0;
    size_t n = 0;
    int wide = host_read8(ctx, address) != 0 && host_read8(ctx, address + 1) == 0;
    while (n + 1 < cap && n < 4096) {
        uint32_t c = wide ? ((uint32_t)host_read8(ctx, address + 2 * n) |
                            ((uint32_t)host_read8(ctx, address + 2 * n + 1) << 8))
                         : (uint32_t)host_read8(ctx, address + n);
        if (!c) break;
        out[n++] = (char)(c & 0xff);
    }
    out[n] = 0;
    return (uint32_t)n;
}

static int load_guest_asset(Context *ctx, uint32_t path_address, uint8_t **data_out, uint32_t *size_out) {
    char path[4096], leaf[256];
    if (!read_guest_path(ctx, path_address, path, sizeof(path))) return 0;
    if (getenv("HLE_PLUGIN_TRACE")) fprintf(stderr, "plugin path \"%s\"\n", path);
    const char *base = path;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
    size_t n = 0;
    while (base[n] && n + 1 < sizeof(leaf)) { leaf[n] = base[n]; n++; }
    leaf[n] = 0;
    if (!n) return 0;
    const char *roots[4];
    const char *env = getenv("NGA_ASSETS");
    roots[0] = env;
    roots[1] = "build/sis-game";
    roots[2] = "assets";
    roots[3] = ".";
    for (int r = 0; r < 4; r++) {
        if (!roots[r]) continue;
        char file[4096];
        snprintf(file, sizeof(file), "%s/%s", roots[r], leaf);
        FILE *fh = fopen(file, "rb");
        if (!fh && strstr(leaf, ".tga")) {
            snprintf(file, sizeof(file), "%s/%.*s.ntx", roots[r], (int)(strlen(leaf) - 4), leaf);
            fh = fopen(file, "rb");
        }
        if (!fh && !strchr(leaf, '.')) {
            snprintf(file, sizeof(file), "%s/%s.ntx", roots[r], leaf);
            fh = fopen(file, "rb");
        }
        if (!fh) { if (getenv("HLE_PLUGIN_TRACE")) fprintf(stderr, "plugin miss %s\n", file); continue; }
        if (getenv("HLE_PLUGIN_TRACE")) fprintf(stderr, "plugin hit %s\n", file);
        if (fseek(fh, 0, SEEK_END) != 0) { fclose(fh); continue; }
        long size = ftell(fh);
        if (size < 0) { fclose(fh); continue; }
        rewind(fh);
        uint8_t *data = malloc((size_t)size ? (size_t)size : 1);
        if (!data) { fclose(fh); continue; }
        if (fread(data, 1, (size_t)size, fh) != (size_t)size) { free(data); fclose(fh); continue; }
        fclose(fh);
        *data_out = data;
        *size_out = (uint32_t)size;
        return 1;
    }
    return 0;
}

static void call_plugin_size(Context *ctx) {
    uint8_t *data = NULL;
    uint32_t size = 0;
    if (load_guest_asset(ctx, ctx->r[1], &data, &size)) {
        free(data);
        if (ctx->r[2]) guest_write32(ctx->r[2], size);
        ctx->r[0] = 0;
    } else {
        ctx->r[0] = 0xffffffffu;
    }
}

static void call_plugin_open(Context *ctx) {
    uint8_t *data = NULL;
    uint32_t size = 0;
    if (getenv("HLE_PLUGIN_TRACE")) { char pbuf[256]; uint32_t n = read_guest_path(ctx, ctx->r[1], pbuf, sizeof(pbuf)); fprintf(stderr, "open cb pathlen=%u path=\"%s\" r1=0x%08X r2=0x%08X\n", n, pbuf, ctx->r[1], ctx->r[2]); }
    if (!load_guest_asset(ctx, ctx->r[1], &data, &size)) { ctx->r[0] = 0xffffffffu; return; }
    free(hle_plugin_data);
    hle_plugin_data = data;
    hle_plugin_size = size;
    hle_plugin_pos = 0;
    guest_write32(hle_plugin_file + 0x10, 0);
    guest_write32(hle_plugin_file + 0x14, size);
    guest_write32(hle_plugin_file + 0x18, 0);
    if (ctx->r[2]) guest_write32(ctx->r[2], hle_plugin_file);
    ctx->r[0] = 0;
}

static uint32_t plugin_file_size(void) { return hle_plugin_size; }

static void call_plugin_file_status(Context *ctx) { ctx->r[0] = 0; }

static void call_plugin_file_seek(Context *ctx) {
    hle_plugin_pos = ctx->r[1];
    if (hle_plugin_pos > hle_plugin_size) hle_plugin_pos = hle_plugin_size;
    ctx->r[0] = 0;
}

static void call_plugin_file_read(Context *ctx) {
    uint32_t count = ctx->r[2];
    uint32_t left = hle_plugin_size - hle_plugin_pos;
    if (count > left) count = left;
    if (ctx->r[1] && count) for (uint32_t i = 0; i < count; i++) host_write8(ctx, ctx->r[1] + i, hle_plugin_data[hle_plugin_pos + i]);
    hle_plugin_pos += count;
    ctx->r[0] = count;
}

static void call_plugin_file_read_stream(Context *ctx) {
    if (!ctx->r[2]) { ctx->r[0] = 0xffffffffu; return; }
    uint32_t count = guest_read32(ctx->r[2]);
    if (getenv("HLE_PLUGIN_TRACE")) fprintf(stderr, "read-stream want=%u pos=%u size=%u r1=0x%08X\n", count, hle_plugin_pos, hle_plugin_size, ctx->r[1]);
    uint32_t left = hle_plugin_size - hle_plugin_pos;
    if (count > left) count = left;
    if (ctx->r[1] && count) for (uint32_t i = 0; i < count; i++) host_write8(ctx, ctx->r[1] + i, hle_plugin_data[hle_plugin_pos + i]);
    hle_plugin_pos += count;
    guest_write32(ctx->r[2], count);
    ctx->r[0] = 0;
}

static void call_plugin_file_close(Context *ctx) { ctx->r[0] = 0; }

static void hle_invoke(int index, Context *ctx) {
    switch (index) {
    case CALL_NOOP: call_noop(ctx); break;
    case CALL_ADD_REF: call_add_ref(ctx); break;
    case CALL_RELEASE: call_release(ctx); break;
    case CALL_IDLE_PUMP: call_idle_pump(ctx); break;
    case CALL_INPUT_COUNT: call_input_count(ctx); break;
    case CALL_INPUT_STATUS: call_input_status(ctx); break;
    case CALL_INPUT_CREATE_DEVICE: call_input_create_device(ctx); break;
    case CALL_KEYPAD_GET: call_keypad_get(ctx); break;
    case CALL_KEYPAD_MAP: call_keypad_map(ctx); break;
    case CALL_DISPLAY_CREATE: call_display_create(ctx); break;
    case CALL_CONFIG_COUNT: call_config_count(ctx); break;
    case CALL_CONFIG_GET: call_config_get(ctx); break;
    case CALL_CONFIG_SIZE: call_config_size(ctx); break;
    case CALL_CONFIG_FORMAT: call_config_format(ctx); break;
    case CALL_WINDOW_CREATE: call_window_create(ctx); break;
    case CALL_WINDOW_SIZE: call_window_size(ctx); break;
    case CALL_BACKBUFFER_CREATE: call_backbuffer_create(ctx); break;
    case CALL_BACKBUFFER_INFO: call_backbuffer_info(ctx); break;
    case CALL_TELEPHONY_BIND: call_telephony_bind(ctx); break;
    case CALL_SAVE_OPEN: call_save_open(ctx); break;
    case CALL_SAVE_SIZE: call_save_size(ctx); break;
    case CALL_AUDIO_CREATE_STREAM: call_audio_create_stream(ctx); break;
    case CALL_AUDIO_INFO: call_audio_info(ctx); break;
    case CALL_RENDERER_CREATE: call_renderer_create(ctx); break;
    case CALL_RENDERER_METHOD: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 1: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 2: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 3: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 4: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 5: call_renderer_method6(ctx); break;
    case CALL_PLUGIN_SIZE: call_plugin_size(ctx); break;
    case CALL_PLUGIN_OPEN: call_plugin_open(ctx); break;
    case CALL_PLUGIN_FILE_READ: call_plugin_file_read(ctx); break;
    case CALL_PLUGIN_FILE_READ_STREAM: call_plugin_file_read_stream(ctx); break;
    case CALL_PLUGIN_FILE_STATUS: call_plugin_file_status(ctx); break;
    case CALL_PLUGIN_FILE_SEEK: call_plugin_file_seek(ctx); break;
    case CALL_PLUGIN_FILE_CLOSE: call_plugin_file_close(ctx); break;
    case CALL_PLUGIN_FILE_SIZE: ctx->r[0] = plugin_file_size(); break;
    case CALL_BACKBUFFER_GET_SIZE: call_backbuffer_get_size(ctx); break;
    case CALL_BACKBUFFER_GET_FORMAT: call_backbuffer_get_format(ctx); break;
    case CALL_BACKBUFFER_GET_PIXELS: call_backbuffer_get_pixels(ctx); break;
    default: call_noop(ctx); break;
    }
}

static void hle_callback(Context *ctx) {
    if (getenv("HLE_TRACE")) fprintf(stderr, "hle %d pc=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X\n", hle_current, ctx->r[14] - 4, ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3]);
    if (getenv("HLE_CALLBACK_TRACE")) fprintf(stderr, "cb enter %d pc=0x%08X lr=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X\n", hle_current, ctx->r[15], ctx->r[14], ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3]);
    hle_invoke(hle_current, ctx);
    if (getenv("HLE_CALLBACK_TRACE")) fprintf(stderr, "cb leave %d r0=0x%08X\n", hle_current, ctx->r[0]);
    import_return(ctx);
}

static uint32_t hle_alloc(Harness *harness, uint32_t size) {
    if (!size) return 0;
    size = (size + 7u) & ~7u;
    if (size > HEAP_SIZE || harness->heap_next > HEAP_SIZE - size) fail("guest heap exhausted", size);
    uint32_t address = HEAP_BASE + harness->heap_next;
    harness->heap_next += size;
    if (getenv("HLE_ALLOC_TRACE")) fprintf(stderr, "alloc 0x%08X size 0x%X lr=0x%08X\n", address, size, active_context ? active_context->r[14] : 0);
    return address;
}

static void hle_factory(Context *ctx) {
    Harness *harness = (Harness *)ctx->user;
    uint32_t id = ctx->r[0];
    uint32_t out = ctx->r[1];
    if (getenv("HLE_OBJECT_TRACE")) fprintf(stderr, "factory id=0x%X out=0x%08X lr=0x%08X\n", id, out, ctx->r[14]);
    if (!out) { ctx->r[0] = 0xffffffffu; return; }
    uint32_t object = object_for_id(harness, id);
    guest_write32(out, object);
    if (getenv("HLE_FN_TRACE") && (id == 0x101u || id == 0x304u)) fprintf(stderr, "factory id=0x%X out=0x%08X -> 0x%08X\n", id, out, object);
    ctx->r[0] = 0;
}


static uint32_t guest_cstr_len(Context *ctx, uint32_t address, uint32_t limit) {
    uint32_t n = 0;
    while (n < limit && host_read8(ctx, address + n)) n++;
    return n;
}

static void guest_sprintf(Context *ctx) {
    uint32_t dest = ctx->r[0];
    uint32_t fmt = ctx->r[1];
    uint32_t args[8];
    int argi = 0;
    args[argi++] = ctx->r[2];
    args[argi++] = ctx->r[3];
    for (int i = 2; i < 8; i++) args[argi++] = guest_read32(ctx->r[13] + (uint32_t)(i - 2) * 4u);
    uint32_t out = dest;
    int consumed = 0;
    char temp[34];
    for (uint32_t i = 0; i < 4096; i++) {
        char c = (char)host_read8(ctx, fmt + i);
        if (!c) break;
        if (c != '%') {
            host_write8(ctx, out++, (uint8_t)c);
            continue;
        }
        i++;
        c = (char)host_read8(ctx, fmt + i);
        if (!c) break;
        if (c == '%') {
            host_write8(ctx, out++, (uint8_t)'%');
            continue;
        }
        int zero = 0, width = 0;
        if (c == '0') { zero = 1; c = (char)host_read8(ctx, fmt + ++i); }
        while (c >= '0' && c <= '9') {
            width = width * 10 + (c - '0');
            c = (char)host_read8(ctx, fmt + ++i);
        }
        while (c == 'l' || c == 'h' || c == 'z') c = (char)host_read8(ctx, fmt + ++i);
        uint32_t value = args[consumed < 8 ? consumed : 7];
        if (consumed < 8) consumed++;
        if (c == 's') {
            uint32_t len = guest_cstr_len(ctx, value, 4096);
            for (uint32_t j = 0; j < len; j++) host_write8(ctx, out++, (uint8_t)host_read8(ctx, value + j));
            continue;
        }
        if (c == 'c') {
            host_write8(ctx, out++, (uint8_t)value);
            continue;
        }
        unsigned base = 10;
        int negative = 0;
        if (c == 'd' || c == 'i') {
            int32_t sv = (int32_t)value;
            if (sv < 0) { negative = 1; value = (uint32_t)(-(int64_t)sv); }
        } else if (c == 'u') {
            base = 10;
        } else if (c == 'x' || c == 'X') {
            base = 16;
        } else {
            host_write8(ctx, out++, (uint8_t)'%');
            host_write8(ctx, out++, (uint8_t)c);
            continue;
        }
        int n = 0;
        uint32_t v = value;
        do {
            unsigned d = v % base;
            temp[n++] = (char)(d < 10 ? '0' + d : (c == 'X' ? 'A' : 'a') + d - 10);
            v /= base;
        } while (v);
        int total = n + (negative ? 1 : 0);
        for (int pad = width - total; pad > 0; pad--) host_write8(ctx, out++, (uint8_t)(zero ? '0' : ' '));
        if (negative) host_write8(ctx, out++, (uint8_t)'-');
        while (n) host_write8(ctx, out++, (uint8_t)temp[--n]);
    }
    host_write8(ctx, out, 0);
    if (getenv("HLE_SPRINTF_TRACE")) fprintf(stderr, "sprintf fmt=0x%08X dst=0x%08X out=0x%08X\n", fmt, dest, out);
    ctx->r[0] = out - dest;
}

static void guest_utf16_sprintf(Context *ctx, uint32_t dest, uint32_t size, uint32_t fmt, uint32_t first_arg) {
    uint32_t args[8];
    int argi = 0;
    args[argi++] = first_arg;
    for (int i = 1; i < 8; i++) args[argi++] = guest_read32(ctx->r[13] + (uint32_t)(i - 1) * 4u);
    uint32_t n = 0;
    int consumed = 0;
    for (uint32_t i = 0;; i++) {
        uint32_t c = host_read8(ctx, fmt + i * 2u) | ((uint32_t)host_read8(ctx, fmt + i * 2u + 1u) << 8);
        if (!c) break;
        if (c == '%') {
            i++;
            c = host_read8(ctx, fmt + i * 2u) | ((uint32_t)host_read8(ctx, fmt + i * 2u + 1u) << 8);
            if (c == '%') {
                if (n + 1 < size) host_write8(ctx, dest + n * 2u, '%');
                if (n + 1 < size) host_write8(ctx, dest + n * 2u + 1u, 0);
                n++;
                continue;
            }
            uint32_t value = args[consumed < 8 ? consumed : 7];
            if (consumed < 8) consumed++;
            if (c == 's') {
                for (uint32_t j = 0;; j++) {
                    uint8_t ch = host_read8(ctx, value + j);
                    if (!ch) break;
                    if (n + 1 < size) { host_write8(ctx, dest + n * 2u, ch); host_write8(ctx, dest + n * 2u + 1u, 0); }
                    n++;
                }
                continue;
            }
            if (c == 'c') {
                if (n + 1 < size) { host_write8(ctx, dest + n * 2u, (uint8_t)value); host_write8(ctx, dest + n * 2u + 1u, 0); }
                n++;
                continue;
            }
            char tmp[34];
            int len;
            if (c == 'd') len = snprintf(tmp, sizeof(tmp), "%d", (int)value);
            else if (c == 'u') len = snprintf(tmp, sizeof(tmp), "%u", (unsigned)value);
            else if (c == 'x') len = snprintf(tmp, sizeof(tmp), "%x", (unsigned)value);
            else if (c == 'X') len = snprintf(tmp, sizeof(tmp), "%X", (unsigned)value);
            else { tmp[0] = '%'; tmp[1] = (char)c; len = 2; }
            for (int j = 0; j < len; j++) {
                if (n + 1 < size) { host_write8(ctx, dest + n * 2u, (uint8_t)tmp[j]); host_write8(ctx, dest + n * 2u + 1u, 0); }
                n++;
            }
            continue;
        }
        if (n + 1 < size) { host_write8(ctx, dest + n * 2u, (uint8_t)c); host_write8(ctx, dest + n * 2u + 1u, 0); }
        n++;
    }
    if (size) { host_write8(ctx, dest + (n < size ? n : size - 1) * 2u, 0); host_write8(ctx, dest + (n < size ? n : size - 1) * 2u + 1u, 0); }
    ctx->r[0] = n;
}

static void hle_import(Context *ctx, const ImportInfo *import) {
    if (getenv("HLE_LIBM_TRACE")) {
        if (!strcmp(import->dll, "libm") && import->ordinal == 4) {
            uint32_t p = ctx->r[9];
            union { double d; uint64_t u; } v; v.u = 0;
            for (int i = 0; i < 8; i++) v.u |= (uint64_t)host_read8(ctx, p + i) << (8 * i);
            char s[33]; int i; for (i = 0; i < 32; i++) { uint8_t c = host_read8(ctx, p + i); if (c < 32 || c > 126) break; s[i] = (char)c; } s[i] = 0;
            union { double d; uint64_t u; } a; a.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            fprintf(stderr, "libm4: r9=0x%08X [r9]=%g asstr=\"%s\" arg=%g lr=0x%08X\n", p, v.d, s, a.d, ctx->r[14]);
        }
        if (!strcmp(import->dll, "libm") && import->ordinal == 122) {
            union { double d; uint64_t u; } a, b;
            a.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0]; b.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            fprintf(stderr, "libm122: a=%g b=%g lr=0x%08X\n", a.d, b.d, ctx->r[14]);
        }
    }
    if (!strcmp(import->dll, "runtime") && import->ordinal == 10) { hle_factory(ctx); return; }
    if (!strcmp(import->dll, "runtime") && import->ordinal == 11) {
        hle_time_us += 16667;
        ctx->r[0] = (uint32_t)hle_time_us;
        ctx->r[1] = (uint32_t)(hle_time_us >> 32);
        return;
    }
    if (!strcmp(import->dll, "runtime") && (import->ordinal == 9 || import->ordinal == 12)) { ctx->r[0] = 0; return; }
    if (!strcmp(import->dll, "ArenaEnv") && import->ordinal == 1) { ctx->r[0] = 0; return; }
    if (!strcmp(import->dll, "libc") && import->ordinal == 31) {
        uint32_t dest = ctx->r[0], src = ctx->r[1], count = ctx->r[2];
        for (uint32_t i = 0; i < count; i++) host_write8(ctx, dest + i, host_read8(ctx, src + i));
        ctx->r[0] = dest;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 216) {
        /* Fixed timestamp for deterministic replays. The loader thread's
           fate (fault vs unwind) varied run to run; wall-clock time() is
           the only nondeterministic input, so pin it while debugging.
           P4 can restore a real clock with a fixed boot offset. */
        const char *fixed = getenv("NGA_FIXED_TIME");
        uint32_t value = fixed ? (uint32_t)strtoul(fixed, NULL, 0) : 1767225600u;
        if (ctx->r[0]) guest_write32(ctx->r[0], value);
        ctx->r[0] = value;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 397) {
        float value;
        memcpy(&value, &ctx->r[0], sizeof(value));
        value = tanf(value);
        memcpy(&ctx->r[0], &value, sizeof(value));
        return;
    }
    if (!strcmp(import->dll, "libstdcpp") && (import->ordinal == 986 || import->ordinal == 988)) {
        ctx->r[0] = 0;
        return;
    }
    if (!strcmp(import->dll, "libstdcpp") && (import->ordinal == 990 || import->ordinal == 992)) {
        ctx->r[0] = hle_alloc((Harness *)ctx->user, ctx->r[0]);
        return;
    }
    if (!strcmp(import->dll, "libstdcpp") && import->ordinal == 453) {
        union { float f; uint32_t u; } out;
        out.f = (float)(int32_t)ctx->r[0];
        ctx->r[0] = out.u;
        return;
    }
    if (!strcmp(import->dll, "libpthread") && import->ordinal == 21) {
        /* Two shapes share this slot: the SDK allocator (small r0 size,
           other regs garbage) and pthread_create (r0 = thread handle in
           guest memory, r2 = code address). The loader spawns FUN_0004E910
           through the second shape; run it synchronously. */
        uint32_t maybe_start = ctx->r[2];
        if (ctx->r[0] >= 0x10000000u && ctx->r[0] < 0x30000000u &&
            maybe_start >= 0x8000u && maybe_start < 0x100000u) {
            guest_write32(ctx->r[0], 1);
            hle_call_guest(ctx, maybe_start, ctx->r[3]);
            ctx->r[0] = 0;
            return;
        }
        ctx->r[0] = hle_alloc((Harness *)ctx->user, ctx->r[0]);
        return;
    }
    if (!strcmp(import->dll, "libpthread") && import->ordinal == 12) {
        /* Dual shape (like ord21): malloc(size) for small r0 (manual port;
           the .prs parser grows its line buffer through here), versus
           setstacksize(attr, size) when r0 is a guest pointer (0x4F1B0
           passes the attr struct at 0x100FFE24). A blanket no-op starved
           the parser and sent error formatting into fatal recursion. */
        if (ctx->r[0] >= 0x10000000u) {
            ctx->r[0] = 0;
            return;
        }
        ctx->r[0] = hle_alloc((Harness *)ctx->user, ctx->r[0]);
        return;
    }
    if (!strcmp(import->dll, "libpthread") && import->ordinal == 1) {
        /* free (manual port libpthread_ord1). */
        ctx->r[0] = 0;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 402) {
        /* toupper: FUN_00065C8C normalizes each char of value-domain tokens
           (e.g. "CONSTANT") through here before the type-table compare in
           FUN_00070A10. Always-0 emptied every token, the lookup failed,
           and the error formatter fell into the fatal 671F4/63680
           recursion that killed the loader thread. */
        int c = (int)(ctx->r[0] & 0xff);
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        ctx->r[0] = (uint32_t)c;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 185) {
        /* isdigit (decomp thunk 0xB8): the double parser FUN_000662E4 tests
           every char through here. Always-0 ended the digit scan
           immediately, every parsed number became 0.0, and the particle
           validator threw the loader thread into the fatal 671F4/63680
           error-format recursion. */
        int c = (int)(ctx->r[0] & 0xff);
        ctx->r[0] = (c >= '0' && c <= '9') ? 1u : 0u;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 191) {
        /* isspace (manual port thunk 0xBE): the .prs comment stripper in
           FUN_0006DA10 tests each char through here. Always-0 broke the
           whitespace skip, shifted the parse, and sent the property parser
           into the fatal 671F4/63680 error-format recursion. */
        int c = (int)(ctx->r[0] & 0xff);
        ctx->r[0] = (c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
                     c == '\v' || c == '\f') ? 1u : 0u;
        return;
    }
    if (!strcmp(import->dll, "euser") && import->ordinal == 613) {
        /* pthread_create: synchronous model. The game spawns the resource
           loader (FUN_0004E910) from FUN_0004F160; run it inline. */
        uint32_t handle = ctx->r[0], start = ctx->r[2], arg = ctx->r[3];
        if (handle) guest_write32(handle, 1);
        if (start) hle_call_guest(ctx, start, arg);
        ctx->r[0] = 0;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 361) {
        uint32_t n = 0;
        while (host_read8(ctx, ctx->r[0] + n)) n++;
        ctx->r[0] = n;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 340) { guest_sprintf(ctx); return; }
    if (!strcmp(import->dll, "libc") && import->ordinal == 390) {
        uint32_t dest = ctx->r[0], size = ctx->r[1], fmt = ctx->r[2], a0 = ctx->r[3];
        if (getenv("HLE_SNPRINTF_TRACE")) { char ab[128]; int i; for(i=0;i<127&&host_read8(ctx,a0+i);i++) ab[i]=(char)host_read8(ctx,a0+i); ab[i]=0; fprintf(stderr, "utf16sprintf dst=0x%08X size=%u a0=0x%08X \"%s\" lr=0x%08X\n", dest,size,a0,ab,ctx->r[14]); }
        guest_utf16_sprintf(ctx, dest, size, fmt, a0);
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 352) {
        uint32_t dst = ctx->r[0], src = ctx->r[1];
        if (getenv("HLE_STRCPY_TRACE")) fprintf(stderr, "strcpy dst=0x%08X src=0x%08X lr=0x%08X\n", dst, src, ctx->r[14]);
        for (uint32_t i = 0; i < 4096; i++) {
            uint8_t c = host_read8(ctx, src + i);
            host_write8(ctx, dst + i, c);
            if (!c) break;
        }
        ctx->r[0] = dst;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 221) {
        ctx->r[0] = hle_alloc((Harness *)ctx->user, ctx->r[0]);
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 401) {
        /* tolower: FUN_0006F484 lowercases the 3-char extension before the
           strcmp chain; without it "ait" never matches and the game takes
           the unsupported-format error path. */
        int c = (int)(ctx->r[0] & 0xff);
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        ctx->r[0] = (uint32_t)c;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 348) {
        /* strchr-or-strcat by argument size (manual port thunk 0x15c): small
           values are strchr, pointers are strcat. The join path in
           FUN_00065EF8 appends ".ntx" through here. */
        uint32_t text = ctx->r[0], arg = ctx->r[1];
        if (arg < 0x10000u) {
            uint32_t p = text;
            for (;; p++) {
                uint8_t c = host_read8(ctx, p);
                if (c == (uint8_t)arg) break;
                if (!c) { p = 0; break; }
            }
            ctx->r[0] = p;
        } else {
            uint32_t n = 0;
            while (host_read8(ctx, text + n)) n++;
            for (uint32_t i = 0;; i++) {
                uint8_t c = host_read8(ctx, arg + i);
                host_write8(ctx, text + n + i, c);
                if (!c) break;
            }
            ctx->r[0] = text;
        }
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 364) {
        /* strncmp, called as libz_ord5 in the decompilation: FUN_0006558C
           compares a resource-name suffix against ".tga"/".TGA"/".png"/
           ".PNG". With no handler it returned 0 (equal), so every suffix
           check passed and extension-less names kept their raw form into
           the format detector. */
        uint32_t left = ctx->r[0], right = ctx->r[1], count = ctx->r[2];
        int diff = 0;
        for (uint32_t i = 0; i < count; i++) {
            int a = host_read8(ctx, left + i), b = host_read8(ctx, right + i);
            if (a != b || !a) { diff = a - b; break; }
        }
        ctx->r[0] = (uint32_t)diff;
        return;
    }
    if (!strcmp(import->dll, "libz") && import->ordinal == 5) {
        uint32_t left = ctx->r[0], right = ctx->r[1], count = ctx->r[2];
        int diff = 0;
        for (uint32_t i = 0; i < count; i++) {
            int a = host_read8(ctx, left + i), b = host_read8(ctx, right + i);
            if (a != b || !a) { diff = a - b; break; }
        }
        ctx->r[0] = (uint32_t)diff;
        return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 350) {
        /* Label says fprintf, but every observed call site passes two C
           strings and branches on equality (format detection in FUN_0006F484,
           qsort/binary-search comparators, BASEMAP checks). The manual port
           proved the same thunk is strcmp (src/organs/ngage_libc.cpp
           thunk_EXT_FUN_0000015e). Trust call shape over the table label. */
        uint32_t left = ctx->r[0], right = ctx->r[1];
        int diff = 0;
        for (uint32_t i = 0; i < 4096; i++) {
            int a = host_read8(ctx, left + i), b = host_read8(ctx, right + i);
            if (a != b || !a) { diff = a - b; break; }
        }
        ctx->r[0] = (uint32_t)diff;
        return;
    }
    if (!strcmp(import->dll, "BBVdl") && import->ordinal == 1) { ctx->r[0] = 0; return; }
    if (!strcmp(import->dll, "BBVdl") && import->ordinal == 3) {
        ctx->r[0] = hle_alloc((Harness *)ctx->user, 4);
        return;
    }
    if (!strcmp(import->dll, "BBVdl") && import->ordinal == 4) {
        char name[16] = {0};
        for (int i = 0; i < 15 && ctx->r[1]; i++) {
            name[i] = (char)host_read8(ctx, ctx->r[1] + (uint32_t)i);
            if (!name[i]) break;
        }
        int call = CALL_RENDERER_CREATE;
        if (strcmp(name, "1")) {
            call = CALL_RENDERER_METHOD;
            if (name[0] >= '2' && name[0] <= '6' && !name[1]) call += name[0] - '1';
        }
        if (getenv("HLE_RENDERER_TRACE")) fprintf(stderr, "BBVdl_ord4 name=%s -> %d lr=0x%08X\n", name, call, ctx->r[14]);
        if (getenv("HLE_BBVDL_NULL6") && !strcmp(name, "6")) { ctx->r[0] = 0; return; }
        ctx->r[0] = HLE_CALL_BASE + (uint32_t)call * HLE_CALL_STRIDE;
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 167) {
        uint32_t dst = ctx->r[0], src = ctx->r[1], count = ctx->r[2];
        for (uint32_t i = 0; i < count; i++) host_write8(ctx, dst + i, host_read8(ctx, src + i));
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 135) {
        uint32_t numerator = ctx->r[0], denominator = ctx->r[1];
        ctx->r[0] = denominator ? numerator / denominator : 0;
        ctx->r[1] = denominator ? numerator % denominator : 0;
        return;
    }
    if (!strcmp(import->dll, "libm")) {
        union { double d; uint64_t u; } x, y, r;
        if (import->ordinal == 122) {
            /* pow: strtod exponent scaling calls pow(10.0, exp) at
               0x66794/0x66FAC/0x66B48 (always exp=0.0 in the .prs files,
               so the scale is a 1.0 no-op there). */
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            r.d = pow(x.d, y.d);
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
            return;
        }
        if (import->ordinal == 4) {
            /* fabs (single double arg; r2/r3 dead at both call sites):
               the NEG path of FUN_000662E4 returns -libm4(magnitude).
               fabs is the only single-arg candidate exact for every
               input (floor/trunc/round corrupt negative fractions);
               all observed calls pass 1.0. */
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            r.d = fabs(x.d);
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
            return;
        }
    }
    if (!strcmp(import->dll, "dfpaeabi")) {
        union { float f; uint32_t u; } a, b;
        union { double d; uint64_t u; } x, y, r;
        switch (import->ordinal) {
        case 8: {
            /* d2iz (decomp mislabels it as a throw at 6e354's call site
               0xCC554 because the same name appears in error paths — but
               those go through the 0xCC5F4 trampoline, which is
               drtaeabi_ord191, not this). Truncates toward zero. */
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            ctx->r[0] = (uint32_t)(int32_t)x.d;
            return;
        }
        case 41: {
            /* i2d (int32 in r0 to double in r0/r1): the second half of
               6e354's integer round-trip check. */
            ctx->r[1] = 0;
            r.d = (double)(int32_t)ctx->r[0];
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
            return;
        }
        case 1: {
            /* dcmpeq (decomp BBVdl_ord1/ord9 family): Z=1 iff equal. 6e354
               uses moveq after it to accept the int only on exact
               round-trip. N/C follow the natural order; only Z is consumed. */
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            ctx->n = (x.d < y.d) ? 1 : 0;
            ctx->z = (x.d == y.d) ? 1 : 0;
            ctx->c = (x.d >= y.d) ? 1 : 0;
            return;
        }
        case 12: {
            /* dadd: the digit accumulator in strtod FUN_000662E4
               (0x66744: acc = acc + digit-double). Unhandled it zeroed
               every parsed value, tripping every range check. */
            union { double d; uint64_t u; } x, y, r;
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            r.d = x.d + y.d;
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
            return;
        }
        case 2:
        case 3: {
            /* Reversed-operand unsigned subtract with flag result (decomp
               BBVdl_ord1/ord3): FUN_000662E4 passes (acc, bound) but the
               digit switch at 0x66698 is reachable only via bhi@0x6663C
               and the normal path falls through bls@0x66624 — both demand
               flags as if computing (bound - acc): C = no borrow. The
               forward (acc-bound) form dead-ends every parse at the
               finalizer, which is exactly the observed stall. */
            uint64_t x = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            uint64_t y = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            uint64_t r = y - x;
            ctx->n = (uint8_t)(r >> 63);
            ctx->z = (r == 0);
            ctx->c = (y >= x);
            ctx->v = (uint8_t)((((y ^ x) & (y ^ r)) >> 63) & 1u);
            return;
        }
        case 20: {
            /* dmul (was mislabeled udivmod): strtod FUN_000662E4 accumulates
               acc*10 through here (0x6660C, second operand always the 10.0
               pool constant); all 48 observed calls are this shape, zero are
               integer-division shaped. */
            union { double d; uint64_t u; } x, y, r;
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            r.d = x.d * y.d;
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
            return;
        }
        case 25:
            a.u = ctx->r[0]; ctx->r[0] = (uint32_t)(int32_t)a.f; return;
        case 37:
            a.u = ctx->r[0]; b.u = ctx->r[1]; a.f = a.f * b.f; ctx->r[0] = a.u; return;
        case 36:
            a.u = ctx->r[0]; b.u = ctx->r[1]; a.f = b.f != 0.0f ? a.f / b.f : 0.0f; ctx->r[0] = a.u; return;
        case 42:
            a.f = (float)(uint32_t)ctx->r[0]; ctx->r[0] = a.u; return;
        case 48: {
            int64_t v = (int64_t)(((uint64_t)ctx->r[1] << 32) | ctx->r[0]);
            a.f = (float)v; ctx->r[0] = a.u; return;
        }
        case 29:
            a.u = ctx->r[0]; b.u = ctx->r[1]; a.f = a.f + b.f; ctx->r[0] = a.u; return;
        default: ctx->r[0] = 0; return;
        }
    }
    if (!strcmp(import->dll, "libm") && import->ordinal == 67) {
        union { float f; uint32_t u; } a, b;
        a.u = ctx->r[0]; b.u = ctx->r[1]; a.f = a.f + b.f; ctx->r[0] = a.u; return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 143) {
        uint32_t dest = ctx->r[0], count = ctx->r[1], size = ctx->r[2], ctor = ctx->r[3];
        if (size) for (uint32_t i = 0; i < count; i++) hle_call_guest(ctx, ctor, dest + i * size);
        ctx->r[0] = dest;
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 144) {
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && (import->ordinal == 146 || import->ordinal == 147)) {
        uint32_t dst = ctx->r[0], src = ctx->r[1], count = ctx->r[2];
        for (uint32_t i = 0; i < count; i++) host_write8(ctx, dst + i, host_read8(ctx, src + i));
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 200) {
        uint32_t count = ctx->r[0], size = ctx->r[1], padding = ctx->r[2], ctor = ctx->r[3];
        if (getenv("HLE_CTOR_TRACE")) fprintf(stderr, "vec%d count=0x%08X r7=0x%08X [r7+8]=0x%08X [r7+0x14]=0x%08X\n", import->ordinal, count, ctx->r[7], guest_read32(ctx->r[7] + 8), guest_read32(ctx->r[7] + 0x14));
        uint32_t dtor = guest_read32(ctx->r[13]);
        uint32_t base = hle_alloc((Harness *)ctx->user, count * size + padding);
        if (base) {
            if (padding >= 4) guest_write32(base, count);
            if (padding >= 8) guest_write32(base + 4, dtor);
        }
        uint32_t elements = base + padding;
        if (elements && size) for (uint32_t i = 0; i < count; i++) hle_call_guest(ctx, ctor, elements + i * size);
        ctx->r[0] = elements;
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 177) {
        ctx->r[0] = hle_alloc((Harness *)ctx->user, ctx->r[0]);
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 194) {
        uint32_t dest = ctx->r[0], count = ctx->r[1], size = ctx->r[2], ctor = ctx->r[3];
        if (size) for (uint32_t i = 0; i < count; i++) hle_call_guest(ctx, ctor, dest + i * size);
        ctx->r[0] = dest;
        return;
    }
    ctx->r[0] = 0;
}

static void host_interpret(Context *ctx, uint32_t address, uint32_t opcode) {
    fprintf(stderr, "harness: unsupported instruction 0x%08X at 0x%08X; stopping\n", opcode, address);
    ctx->r[15] = address;
    ctx->exit = EXIT_UNWIND;
}

static void import_return(Context *ctx) {
    uint32_t link = ctx->r[14];
    ctx->thumb = (uint8_t)(link & 1);
    ctx->r[15] = link & ~1u;
}

static void hle_switch8(Context *ctx) {
    uint32_t lr = ctx->r[14];
    uint32_t index = ctx->r[3];
    uint32_t count = host_read8(ctx, lr - 1);
    uint32_t offset = host_read8(ctx, lr + (index < count ? index : count));
    uint32_t target = lr + (offset << 1);
    if (getenv("HLE_TRACE")) fprintf(stderr, "switch8 lr=0x%08X index=%u count=%u offset=0x%02X target=0x%08X\n", lr, index, count, offset, target);
    ctx->r[15] = target & ~1u;
    ctx->thumb = (uint8_t)(target & 1u);
}

static void import_stub(Context *ctx) {
    Harness *harness = (Harness *)ctx->user;
    int index = harness->current_import;
    ImportInfo *import = NULL;
    if (index >= 0 && (size_t)index < harness->import_count) {
        import = &harness->imports[index];
        if (harness->trace_imports) {
            fprintf(stderr, "import %s_ord%u from 0x%08X (r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X)\n",
                    import->dll, import->ordinal, ctx->r[14], ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3]);
        }
    }
    int seen = harness->hle_count++;
    if (harness->stop_on_import && seen >= harness->stop_after) {
        ctx->exit = EXIT_UNWIND;
        return;
    }
    if (harness->hle && import) {
        if (!strcmp(import->dll, "drtrvct2_2") && import->ordinal == 28) {
            hle_switch8(ctx);
            return;
        }
        hle_import(ctx, import);
    } else {
        ctx->r[0] = 0;
    }
    import_return(ctx);
}

static Code host_lookup(Context *ctx, uint32_t address) {
    Harness *harness = (Harness *)ctx->user;
    uint32_t aligned = address & ~1u;
    if (aligned >= HLE_CALL_BASE && aligned < HLE_CALL_BASE + HLE_MAX_CALLS * HLE_CALL_STRIDE) {
        hle_current = (int)((aligned - HLE_CALL_BASE) / HLE_CALL_STRIDE);
        return hle_callback;
    }
    if (aligned >= STUB_BASE && aligned < STUB_BASE + (uint32_t)harness->import_count * STUB_STRIDE) {
        harness->current_import = (int)((aligned - STUB_BASE) / STUB_STRIDE);
        return import_stub;
    }
    if (getenv("HLE_FN_TRACE")) {
        static int update_count, load_count, v4_count, v6_count, app_count;
        uint32_t obj = ctx->r[0];
        uint32_t state = (obj >= 0x20000000u && obj < 0x24000000u) ? guest_read32(obj + 0x3c) : 0xFFFFFFFFu;
        uint32_t vt = (obj >= 0x20000000u && obj < 0x24000000u) ? guest_read32(obj) : 0;
        if (aligned == 0x3B130u && update_count++ < 8)
            fprintf(stderr, "fn vfunc5 obj=0x%08X state=%u vt=0x%08X r5=0x%08X lr=0x%08X\n", obj, state, vt, ctx->r[5], ctx->r[14]);
        if (aligned == 0x3B8A4u && load_count++ < 8)
            fprintf(stderr, "fn vfunc6/load obj=0x%08X state=%u vt=0x%08X r0=0x%08X r1=0x%08X r4=0x%08X r5=0x%08X r9=0x%08X lr=0x%08X\n", obj, state, vt, ctx->r[0], ctx->r[1], ctx->r[4], ctx->r[5], ctx->r[9], ctx->r[14]);
        if (aligned == 0x3B034u && v4_count++ < 20000 && (v4_count <= 8 || v4_count % 500 == 0))
            fprintf(stderr, "fn vfunc4 #%d obj=0x%08X state=%u t=0x%08X lr=0x%08X\n", v4_count, obj, state, obj >= 0x20000000u && obj < 0x24000000u ? guest_read32(obj + 0x54) : 0, ctx->r[14]);
        if (aligned == 0x3AF58u && v6_count++ < 8)
            fprintf(stderr, "fn vfunc3 obj=0x%08X state=%u vt=0x%08X r0=0x%08X r1=0x%08X r5=0x%08X lr=0x%08X slot3=0x%08X\n", obj, state, vt, ctx->r[0], ctx->r[1], ctx->r[5], ctx->r[14], vt ? guest_read32(vt + 0xc) : 0);
        if (aligned == 0x1AC98u && app_count++ < 20000 && (app_count <= 8 || app_count % 500 == 0)) {
            union { float f; uint32_t u; } d; d.u = ctx->r[1];
            fprintf(stderr, "fn app_tick #%d obj=0x%08X dt=%g(0x%08X) lr=0x%08X c8=0x%08X c4=0x%08X\n",
                    app_count, ctx->r[0], d.f, ctx->r[1], ctx->r[14],
                    ctx->r[0] ? guest_read32(ctx->r[0] + 0x3c8) : 0,
                    ctx->r[0] ? guest_read32(ctx->r[0] + 0x3c4) : 0);
        }
        if (aligned == 0x4E37Cu) fprintf(stderr, "fn loader obj=0x%08X lr=0x%08X\n", ctx->r[0], ctx->r[14]);
        if (aligned == 0x69C7Cu) fprintf(stderr, "fn setup lr=0x%08X\n", ctx->r[14]);
        if (aligned == 0x3D5D8u) fprintf(stderr, "fn texload obj=0x%08X idptr=0x%08X id=0x%08X id2=0x%08X lr=0x%08X\n", ctx->r[0], ctx->r[1], guest_read32(ctx->r[1]), guest_read32(ctx->r[1]+4), ctx->r[14]);
        if (aligned == 0x4E978u) fprintf(stderr, "boot before setup lr=0x%08X\n", ctx->r[14]);
        if (aligned == 0x4E9B8u) fprintf(stderr, "boot cleanup lr=0x%08X\n", ctx->r[14]);
        if (aligned == 0x4F31Cu) fprintf(stderr, "fn queue obj=0x%08X resource=0x%08X lr=0x%08X\n", ctx->r[0], ctx->r[1], ctx->r[14]);
    }
    if (getenv("NGA_DUMP_FB")) {
        static int dump_blits;
        static int dump_done;
        /* Dump on entry to blit #N: blits 1..N-1 are then complete in the
           buffer. (Tick-based capture proved too early: vfunc4 ticks run
           ahead of the first draw.) */
        if (!dump_done && aligned == 0x3D22Cu && ++dump_blits >= atoi(getenv("NGA_DUMP_FB"))) {
            dump_done = 1;
            if (hle_framebuffer) dump_framebuffer_png(ctx, dump_blits);
            else fprintf(stderr, "fb dump: no framebuffer yet\n");
        }
    }
    if (getenv("NGA_DUMP_SEQ")) {
        /* Frame sequence: dump every Nth vfunc4 tick into tmp/fb-seq/.
           One tick = 33.3ms game time, so N=6 gives 0.2s spacing. */
        static int seq_tick;
        static int seq_no;
        static int seq_made;
        int step = atoi(getenv("NGA_DUMP_SEQ"));
        if (aligned == 0x3B034u && step > 0 && ++seq_tick % step == 0 && hle_framebuffer) {
            char path[64];
            if (!seq_made) { mkdir("tmp/fb-seq", 0755); seq_made = 1; }
            snprintf(path, sizeof(path), "tmp/fb-seq/fb-%05d.png", ++seq_no);
            dump_framebuffer_png_to(ctx, path);
            fprintf(stderr, "fb seq: %s (tick %d)\n", path, seq_tick);
        }
    }
    for (uint32_t i = 0; i < recomp_entry_count; i++) {
        if (recomp_entries[i].address == address) return recomp_entries[i].code;
    }
    if (getenv("HLE_UNWIND_TRACE"))
        fprintf(stderr, "lookup miss address=0x%08X lr=0x%08X r0=0x%08X r15=0x%08X thumb=%u\n", address, ctx->r[14], ctx->r[0], ctx->r[15], ctx->thumb);
    return NULL;
}

static const Host host = {
    host_read8, host_read16, host_read32,
    host_write8, host_write16, host_write32,
    host_interpret, host_lookup,
};

static uint32_t number(const char *text) {
    char *end = NULL;
    unsigned long value = strtoul(text, &end, 0);
    if (!end || *end) {
        fprintf(stderr, "bad number %s\n", text);
        exit(2);
    }
    return (uint32_t)value;
}

static uint8_t *read_file(const char *path, size_t *size) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        fprintf(stderr, "could not open %s: %s\n", path, strerror(errno));
        exit(1);
    }
    if (fseek(file, 0, SEEK_END) != 0) fail("could not seek", 0);
    long length = ftell(file);
    if (length < 0) fail("could not size", 0);
    rewind(file);
    uint8_t *bytes = malloc((size_t)length ? (size_t)length : 1);
    if (!bytes) fail("out of memory", 0);
    if (fread(bytes, 1, (size_t)length, file) != (size_t)length) fail("could not read", 0);
    fclose(file);
    *size = (size_t)length;
    return bytes;
}

static void load_imports(Harness *harness, const char *path) {
    FILE *file = fopen(path, "r");
    if (!file) {
        fprintf(stderr, "could not open %s: %s\n", path, strerror(errno));
        exit(1);
    }
    char line[256];
    while (fgets(line, sizeof(line), file) && harness->import_count < MAX_IMPORTS) {
        unsigned address = 0, ordinal = 0;
        char dll[48] = {0};
        if (sscanf(line, "%x\t%47[^\t]\t%u", &address, dll, &ordinal) == 3) {
            ImportInfo *import = &harness->imports[harness->import_count++];
            import->address = address;
            import->ordinal = ordinal;
            snprintf(import->dll, sizeof(import->dll), "%s", dll);
        }
    }
    fclose(file);
}

static void load_image(Harness *harness, const char *dir) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/image.txt", dir);
    FILE *meta = fopen(path, "r");
    if (!meta) {
        fprintf(stderr, "could not open %s: %s\n", path, strerror(errno));
        exit(1);
    }
    char line[512];
    while (fgets(line, sizeof(line), meta)) {
        char key[64] = {0};
        char value[400] = {0};
        if (sscanf(line, "%63[^=]=%399[^\n]", key, value) != 2) continue;
        if (!strcmp(key, "code_base")) harness->code_base = number(value);
        else if (!strcmp(key, "data_base")) harness->data_base = number(value);
        else if (!strcmp(key, "bss_size")) harness->bss_size = number(value);
        else if (!strcmp(key, "entry")) harness->entry = number(value);
    }
    fclose(meta);
    snprintf(path, sizeof(path), "%s/text.bin", dir);
    harness->text = read_file(path, &harness->text_size);
    snprintf(path, sizeof(path), "%s/data.bin", dir);
    harness->data = read_file(path, &harness->data_size);
    snprintf(path, sizeof(path), "%s/imports.tsv", dir);
    load_imports(harness, path);
}

int main(int argc, char **argv) {
    const char *dir = "build/recomp/game";
    uint32_t start = 0x5A240;
    uint32_t budget = 1000000;
    int thumb = 0;
    Harness harness = {0};
    harness.trace_imports = 1;
    harness.stop_on_import = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dir") && i + 1 < argc) dir = argv[++i];
        else if (!strcmp(argv[i], "--start") && i + 1 < argc) start = number(argv[++i]);
        else if (!strcmp(argv[i], "--budget") && i + 1 < argc) budget = number(argv[++i]);
        else if (!strcmp(argv[i], "--thumb")) thumb = 1;
        else if (!strcmp(argv[i], "--run-imports")) harness.stop_on_import = 0;
        else if (!strcmp(argv[i], "--stop-on-import")) harness.stop_on_import = 1;
        else if (!strcmp(argv[i], "--stop-import") && i + 1 < argc) harness.stop_after = (int)number(argv[++i]);
        else if (!strcmp(argv[i], "--dump-stack")) harness.dump_stack = 1;
        else if (!strcmp(argv[i], "--hle")) harness.hle = 1;
        else if (!strcmp(argv[i], "--quiet-imports")) harness.trace_imports = 0;
        else {
            fprintf(stderr, "usage: %s [--dir dir] [--start address] [--thumb] [--budget n] [--run-imports] [--stop-on-import] [--stop-import n] [--dump-stack] [--hle] [--quiet-imports]\n", argv[0]);
            return 2;
        }
    }

    load_image(&harness, dir);
    printf("image: code 0x%08X+0x%zX, data 0x%08X+0x%zX, bss 0x%X, entry 0x%08X, %zu imports\n",
           harness.code_base, harness.text_size, harness.data_base, harness.data_size,
           harness.bss_size, harness.entry, harness.import_count);

    map_region(harness.code_base, harness.text, harness.text_size);
    map_region(harness.data_base, harness.data, harness.data_size);
    map_region(harness.data_base + (uint32_t)harness.data_size, NULL, harness.bss_size);
    map_region(STACK_BASE, NULL, STACK_SIZE);
    map_region(HEAP_BASE, NULL, HEAP_SIZE);
    map_region(HLE_OBJECT_BASE, NULL, 0x4000);
    map_region(HLE_VTABLE_BASE, NULL, 0x4000);
    hle_init(&harness);

    for (size_t i = 0; i < harness.import_count; i++) {
        guest_write32(harness.imports[i].address, STUB_BASE + (uint32_t)i * STUB_STRIDE);
    }

    uint32_t vfp[64] = {0};
    uint32_t fpscr = 0;
    Context ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.r[13] = STACK_BASE + STACK_SIZE - 0x100;
    ctx.r[14] = RETURN_SENTINEL;
    ctx.r[15] = start & ~1u;
    ctx.thumb = thumb || (start & 1);
    ctx.budget = (int32_t)budget;
    ctx.read_pages = read_pages;
    ctx.write_pages = write_pages;
    ctx.vfp = vfp;
    ctx.fpscr = &fpscr;
    ctx.host = &host;
    ctx.user = &harness;

    uint32_t key = (start & ~1u) | ctx.thumb;
    Code code = host_lookup(&ctx, key);
    if (!code) {
        fprintf(stderr, "no generated code at 0x%08X (thumb=%u)\n", start, ctx.thumb);
        return 1;
    }

    printf("run: 0x%08X thumb=%u budget=%u\n", start & ~1u, ctx.thumb, budget);
    long rounds = 1;
    if (getenv("NGA_BUDGET_ROUNDS")) { rounds = atol(getenv("NGA_BUDGET_ROUNDS")); if (rounds < 1) rounds = 1; }
    /* The host stack (and with it the guest call chain) is gone whenever
       code() returns, but the guest stack in memory still holds every
       return address: each resumed function returns to its guest caller
       via r15, so re-dispatching from r15 reconstructs the chain. */
    long refills = 0;
    for (long iter = 0; ; iter++) {
        active_context = &ctx;
        code(&ctx);
        active_context = NULL;
        if (ctx.exit == EXIT_BUDGET && refills + 1 < rounds) {
            refills++;
            ctx.budget = (int32_t)budget;
            ctx.exit = EXIT_NONE;
            printf("resume: refill %ld pc=0x%08X\n", refills + 1, ctx.r[15] & ~1u);
            fflush(stdout);
        } else if (ctx.exit == EXIT_BUDGET) {
            break;
        } else if (ctx.exit == EXIT_NONE && ctx.r[15] != RETURN_SENTINEL &&
                   iter < 1000000) {
            /* Leaf returned to its guest caller: keep going. Anything else
               (UNWIND, sentinel) ends the run exactly as before. */
        } else {
            break;
        }
        uint32_t key2 = (ctx.r[15] & ~1u) | ctx.thumb;
        code = host_lookup(&ctx, key2);
        if (!code) { fprintf(stderr, "resume: no code at 0x%08X\n", ctx.r[15]); break; }
    }
    if (getenv("NGA_DUMP_END") && hle_framebuffer) dump_framebuffer_png(&ctx, 9999);
    printf("stop: exit=%u thumb=%u budget=%d hle=%d n=%u z=%u c=%u v=%u\n",
           ctx.exit, ctx.thumb, ctx.budget, harness.hle_count, ctx.n, ctx.z, ctx.c, ctx.v);
    for (int i = 0; i < 16; i++) printf("r%-2d=0x%08X%s", i, ctx.r[i], (i % 4 == 3) ? "\n" : " ");
    if (harness.dump_stack) {
        uint32_t at = STACK_BASE + STACK_SIZE - 0x200;
        printf("mem 0x%08X ", at);
        for (uint32_t i = 0; i < 0x100; i++) printf("%02X", page_for(at + i, 0)[(at + i) & (PAGE_SIZE - 1)]);
        printf("\n");
        uint32_t data_at = harness.data_base;
        size_t data_len = harness.data_size + harness.bss_size;
        printf("mem 0x%08X ", data_at);
        for (size_t i = 0; i < data_len; i++) printf("%02X", page_for(data_at + (uint32_t)i, 0)[(data_at + (uint32_t)i) & (PAGE_SIZE - 1)]);
        printf("\n");
    }
    return ctx.exit ? 1 : 0;
}
