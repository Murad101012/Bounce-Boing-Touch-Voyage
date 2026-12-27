/* A small host for the code armlift generates. It maps the E32 text and
 * data at their original addresses, patches each import slot to a synthetic
 * trampoline, and runs a chosen entry until the code asks the host for
 * something. This is the P1 smoke harness, not the game runtime yet. */

#include "recomp.h"
#ifdef __vita__
#define NGA_NGAGE
#include "platform.h"
#endif
#ifdef NGA_NGAGE
#include "ngage.h"
#endif

#include <errno.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define nga_mkdir_one(p) _mkdir(p)
#define nga_chdir(p) _chdir(p)
static inline int nga_setenv_nooverwrite(const char *k, const char *v) {
    if (getenv(k)) return 0;
    return _putenv_s(k, v);
}
static inline int nga_replace_file(const char *src, const char *dst) {
    remove(dst);
    return rename(src, dst);
}
#else
#include <unistd.h>
#define nga_mkdir_one(p) mkdir((p), 0755)
#define nga_chdir(p) chdir(p)
#define nga_setenv_nooverwrite(k, v) setenv((k), (v), 0)
#ifdef __vita__
#define nga_replace_file(src, dst) vita_replace_file((src), (dst))
#else
#define nga_replace_file(src, dst) rename((src), (dst))
#endif
#endif
#ifdef NGA_FBDEV
#include "nga_fbdev_shim.h"
#else
#include <SDL3/SDL.h>
#if defined(__ANDROID__) || defined(_WIN32)
#include <SDL3/SDL_main.h>
#endif
#if !defined(__ANDROID__) && !defined(__vita__)
#include "app_icon.h"
#endif
#endif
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
#define HLE_MAX_OBJECTS 32
#define HLE_MAX_CALLS 128
#define HEAP_BASE 0x20000000u
#ifdef NGA_NGAGE
#define HEAP_SIZE (96u << 20)
#else
#define HEAP_SIZE 0x10000000u
#endif

typedef struct {
    uint32_t address;
    char dll[48];
    uint32_t ordinal;
    Code fast_code;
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
    CALL_SAVE_CREATE,
    CALL_SAVE_OPEN,
    CALL_SAVE_DELETE,
    CALL_SAVE_SIZE,
    CALL_SAVE_FILE_READ,
    CALL_SAVE_FILE_WRITE,
    CALL_SAVE_FILE_CLOSE,
    CALL_AUDIO_CREATE_STREAM,
    CALL_AUDIO_INFO,
    CALL_RENDERER_CREATE,
    CALL_RENDERER_METHOD,
    CALL_PLUGIN_SIZE = 40,
    CALL_PLUGIN_OPEN,
    CALL_PLUGIN_LICENSE_STATE,
    CALL_PLUGIN_FILE_READ,
    CALL_PLUGIN_FILE_READ_STREAM,
    CALL_PLUGIN_FILE_STATUS,
    CALL_PLUGIN_FILE_SEEK,
    CALL_PLUGIN_FILE_CLOSE,
    CALL_PLUGIN_FILE_SIZE,
    CALL_BACKBUFFER_GET_SIZE,
    CALL_BACKBUFFER_GET_FORMAT,
    CALL_BACKBUFFER_GET_PIXELS,
    CALL_GAME_SERVICE_DONE,
    CALL_ACHIEVEMENT_SET_OBSERVER,
    CALL_ACHIEVEMENT_REPORT,
    CALL_AUDIO_STREAM_SET_FORMAT,
    CALL_AUDIO_STREAM_START,
    CALL_AUDIO_STREAM_STOP,
    CALL_AUDIO_STREAM_PAUSE,
    CALL_AUDIO_BUF_LOCK,
    CALL_AUDIO_BUF_UNLOCK,
    CALL_AUDIO_STREAM_PLAY,
};

extern const Entry recomp_entries[];
extern const uint32_t recomp_entry_count;
/* Second image: NRenderer16 software rasterizer, rebased to 0x11000000
   (tools/armlift/rebase_e32.py). Stage 1: load + map + dispatch. */
extern const Entry nr_recomp_entries[];
extern const uint32_t nr_recomp_entry_count;
static uint8_t *nr_image;
static size_t nr_image_size;
static void load_nrenderer(Harness *harness);

static uint8_t *read_pages[PAGE_COUNT];
#ifdef NGA_NGAGE
/* All mappings are read/write. Share the two 4 MiB pointer tables. */
static uint8_t **const write_pages = read_pages;
#else
static uint8_t *write_pages[PAGE_COUNT];
#endif

static uint32_t guest_read32(uint32_t address);
static uint32_t hle_alloc(Harness *harness, uint32_t size);
static Context *active_context;
static FILE *nga_log_fp;
static int nga_log_fd = -1;
static int nga_clean_exit;
static uint64_t nga_log_t0_ns;
static uint64_t nga_frame_count;
static float nga_last_dt;

typedef struct { uint32_t pc, lr, r0, r1; } NgaPcTrace;
typedef struct { const char *dll; uint32_t ord, lr, r0, r1; } NgaImpTrace;
typedef struct { int call_id; uint32_t lr, r0, r1, r2; } NgaHleTrace;
static NgaPcTrace nga_pc_ring[64];
static uint32_t nga_pc_ring_idx;
static NgaImpTrace nga_imp_ring[32];
static uint32_t nga_imp_ring_idx;
static NgaHleTrace nga_hle_ring[32];
static uint32_t nga_hle_ring_idx;

static uint64_t nga_monotonic_ns(void);

static void nga_logf(const char *fmt, ...) {
    if (!nga_log_fp) return;
    uint64_t now = nga_monotonic_ns();
    if (!nga_log_t0_ns) nga_log_t0_ns = now;
    double secs = (double)(now - nga_log_t0_ns) / 1e9;
    fprintf(nga_log_fp, "[%8.3fs] ", secs);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(nga_log_fp, fmt, ap);
    va_end(ap);
    fputc('\n', nga_log_fp);
    fflush(nga_log_fp);
}

#ifdef __vita__
#define nga_logf(...) ((void)0)
#define printf(...) ((void)0)
#define fprintf(stream, ...) ((stream) == stderr ? 0 : (fprintf)((stream), __VA_ARGS__))
#endif
static void nga_dump_trace_state(FILE *out, const char *reason, const Context *ctx) {
#ifdef __vita__
    return;
#endif
    if (!out) return;
    fprintf(out, "=== NGA TRACE DUMP (%s) frames=%llu last_dt=%.6f ===\n",
            reason, (unsigned long long)nga_frame_count, nga_last_dt);
    if (ctx) {
        fprintf(out, "ctx: exit=%u thumb=%u budget=%d n=%u z=%u c=%u v=%u\n",
                ctx->exit, ctx->thumb, ctx->budget, ctx->n, ctx->z, ctx->c, ctx->v);
        for (int i = 0; i < 16; i++) {
            fprintf(out, "  r%-2d=0x%08X%s", i, ctx->r[i], (i % 4 == 3) ? "\n" : "");
        }
        if (ctx->user) {
            Harness *h = (Harness *)ctx->user;
            fprintf(out, "harness: hle_count=%d objects=%zu heap_used=0x%X/0x%X\n",
                    h->hle_count, h->object_count, h->heap_next, HEAP_SIZE);
        }
    }
    fprintf(out, "recent guest lookups (oldest -> newest):\n");
    uint32_t pc_n = nga_pc_ring_idx < 64 ? nga_pc_ring_idx : 64;
    for (uint32_t i = 0; i < pc_n; i++) {
        const NgaPcTrace *e = &nga_pc_ring[(nga_pc_ring_idx - pc_n + i) & 63u];
        fprintf(out, "  pc=0x%08X lr=0x%08X r0=0x%08X r1=0x%08X\n", e->pc, e->lr, e->r0, e->r1);
    }
    fprintf(out, "recent imports (oldest -> newest):\n");
    uint32_t imp_n = nga_imp_ring_idx < 32 ? nga_imp_ring_idx : 32;
    for (uint32_t i = 0; i < imp_n; i++) {
        const NgaImpTrace *e = &nga_imp_ring[(nga_imp_ring_idx - imp_n + i) & 31u];
        fprintf(out, "  %s_ord%u lr=0x%08X r0=0x%08X r1=0x%08X\n",
                e->dll ? e->dll : "?", e->ord, e->lr, e->r0, e->r1);
    }
    fprintf(out, "recent HLE calls (oldest -> newest):\n");
    uint32_t hle_n = nga_hle_ring_idx < 32 ? nga_hle_ring_idx : 32;
    for (uint32_t i = 0; i < hle_n; i++) {
        const NgaHleTrace *e = &nga_hle_ring[(nga_hle_ring_idx - hle_n + i) & 31u];
        fprintf(out, "  hle=%d lr=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X\n",
                e->call_id, e->lr, e->r0, e->r1, e->r2);
    }
    fflush(out);
}

#if !defined(_WIN32) && !defined(__vita__)
static void nga_signal_handler(int sig, siginfo_t *info, void *ucontext) {
    (void)ucontext;
    const char *name = strsignal(sig);
    if (nga_log_fp) {
        fprintf(nga_log_fp, "\n!!! FATAL SIGNAL %d (%s) si_code=%d si_addr=%p !!!\n",
                sig, name ? name : "?", info ? info->si_code : 0, info ? info->si_addr : NULL);
        nga_dump_trace_state(nga_log_fp, "signal", active_context);
        fprintf(nga_log_fp, "native backtrace:\n");
        fflush(nga_log_fp);
    }
    fprintf(stderr, "\n!!! FATAL SIGNAL %d (%s) si_addr=%p !!!\n",
            sig, name ? name : "?", info ? info->si_addr : NULL);
    nga_dump_trace_state(stderr, "signal", active_context);
#ifdef __GLIBC__
    void *bt[48];
    int nbt = backtrace(bt, 48);
    if (nga_log_fd >= 0) backtrace_symbols_fd(bt, nbt, nga_log_fd);
    backtrace_symbols_fd(bt, nbt, STDERR_FILENO);
#endif
#ifdef NGA_FBDEV
    nga_fbdev_restore_tty();
#endif
    nga_clean_exit = 1;
    _exit(128 + sig);
}
#endif

static void nga_atexit_handler(void) {
    if (!nga_clean_exit && nga_log_fp) {
        nga_logf("UNEXPECTED EXIT via exit() without normal shutdown!");
        nga_dump_trace_state(nga_log_fp, "atexit", active_context);
    }
    if (nga_log_fp) {
        fclose(nga_log_fp);
        nga_log_fp = NULL;
        nga_log_fd = -1;
    }
}

static void nga_init_logging(int argc, char **argv) {
    const char *w = getenv("NGA_WINDOW");
    const char *l = getenv("NGA_LOG");
    const char *lp = getenv("NGA_LOG_FILE");
    int want = (l && l[0] && l[0] != '0') || (w && w[0] && w[0] != '0') || (lp && lp[0]);
    if (!want) return;

#ifndef __vita__
    nga_mkdir_one("tmp");
#endif
    const char *path = (lp && lp[0]) ? lp : "tmp/nga-session.log";
    nga_log_fp = fopen(path, "w");
    if (!nga_log_fp) return;
#ifdef _WIN32
    nga_log_fd = _fileno(nga_log_fp);
#else
    nga_log_fd = fileno(nga_log_fp);
#endif
    nga_log_t0_ns = nga_monotonic_ns();

    time_t now_t = time(NULL);
    struct tm tm_now;
#ifdef _WIN32
    localtime_s(&tm_now, &now_t);
#else
    localtime_r(&now_t, &tm_now);
#endif
    char tbuf[64];
    strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M:%S", &tm_now);
    nga_logf("SESSION START %s pid=%d", tbuf, (int)getpid());
    fprintf(nga_log_fp, "  argv:");
    for (int i = 0; i < argc; i++) fprintf(nga_log_fp, " %s", argv[i]);
    fprintf(nga_log_fp, "\n  env: NGA_WINDOW=%s NGA_FIXED_TIME=%s NGA_BUDGET_ROUNDS=%s NGA_FPS=%s NGA_REALTIME=%s\n",
            getenv("NGA_WINDOW") ? getenv("NGA_WINDOW") : "(unset)",
            getenv("NGA_FIXED_TIME") ? getenv("NGA_FIXED_TIME") : "(unset)",
            getenv("NGA_BUDGET_ROUNDS") ? getenv("NGA_BUDGET_ROUNDS") : "(unset)",
            getenv("NGA_FPS") ? getenv("NGA_FPS") : "(unset)",
            getenv("NGA_REALTIME") ? getenv("NGA_REALTIME") : "(unset)");
    fflush(nga_log_fp);

#if !defined(_WIN32) && !defined(__vita__)
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = nga_signal_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    int sigs[] = { SIGSEGV, SIGABRT, SIGFPE, SIGILL, SIGBUS, SIGTERM, SIGHUP };
    for (size_t i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++) {
        sigaction(sigs[i], &sa, NULL);
    }
#endif
    atexit(nga_atexit_handler);
}

#ifdef __vita__
static void gles_memory_snapshot(const char *event);
#endif

static void fail(const char *what, uint32_t address) {
    fprintf(stderr, "harness: %s at 0x%08X\n", what, address);
    nga_logf("FAIL: %s at 0x%08X", what, address);
#ifdef __vita__
    gles_memory_snapshot("guest-fault");
#endif
    nga_dump_trace_state(nga_log_fp, what, active_context);
    nga_dump_trace_state(stderr, what, active_context);
    nga_clean_exit = 1;
    exit(1);
}

static int hle_watch_inited = 0;
static int hle_watch_on = 0;
static uint32_t hle_watch_addr = 0;

static uint8_t *page_for(uint32_t address, int write) {
    if (__builtin_expect(!hle_watch_inited, 0)) {
        hle_watch_inited = 1;
        const char *w = getenv("HLE_WATCH_ADDR");
        if (w && w[0]) { hle_watch_on = 1; hle_watch_addr = (uint32_t)strtoul(w, 0, 0); }
    }
    if (__builtin_expect(write && hle_watch_on && address == hle_watch_addr && active_context != NULL, 0)) {
        fprintf(stderr, "watch write 0x%08X pc=0x%08X\n", address, active_context->r[15]);
    }
    uint8_t **pages = write ? write_pages : read_pages;
    uint8_t *page = pages[address >> PAGE_SHIFT];
    if (!page) {
        if (active_context) {
            fprintf(stderr, "fault pc=0x%08X lr=0x%08X\n", active_context->r[15], active_context->r[14]);
            for (int i = 0; i < 14; i += 2) fprintf(stderr, "  r%d=0x%08X r%d=0x%08X\n", i, active_context->r[i], i + 1, active_context->r[i + 1]);
            uint32_t r7 = active_context->r[7], pm_mask = PAGE_SIZE - 1u;
            if (r7 >= 0x20000000u && r7 < 0x30000000u && read_pages[(r7 + 0x140u) >> PAGE_SHIFT]) {
                fprintf(stderr, "  r7 trig: +f0=%d +124=%d +128=%d +13c=%d +140=%d\n",
                    *(int32_t *)(read_pages[(r7 + 0xf0u) >> PAGE_SHIFT] + ((r7 + 0xf0u) & pm_mask)),
                    *(int32_t *)(read_pages[(r7 + 0x124u) >> PAGE_SHIFT] + ((r7 + 0x124u) & pm_mask)),
                    *(int32_t *)(read_pages[(r7 + 0x128u) >> PAGE_SHIFT] + ((r7 + 0x128u) & pm_mask)),
                    *(int32_t *)(read_pages[(r7 + 0x13cu) >> PAGE_SHIFT] + ((r7 + 0x13cu) & pm_mask)),
                    *(int32_t *)(read_pages[(r7 + 0x140u) >> PAGE_SHIFT] + ((r7 + 0x140u) & pm_mask)));
                uint32_t acts = *(uint32_t *)(read_pages[(r7 + 0xecu) >> PAGE_SHIFT] + ((r7 + 0xecu) & pm_mask));
                if (acts >= 0x20000000u && acts < 0x30000000u && read_pages[acts >> PAGE_SHIFT]) {
                    for (int ai = 0; ai < 3; ai++) {
                        uint32_t ap = *(uint32_t *)(read_pages[(acts + ai * 4u) >> PAGE_SHIFT] + ((acts + ai * 4u) & pm_mask));
                        if (ap >= 0x20000000u && ap < 0x30000000u && read_pages[(ap + 0x10u) >> PAGE_SHIFT]) {
                            uint32_t tp = *(uint32_t *)(read_pages[(ap + 0x10u) >> PAGE_SHIFT] + ((ap + 0x10u) & pm_mask));
                            uint32_t dp = *(uint32_t *)(read_pages[(ap + 0x8u) >> PAGE_SHIFT] + ((ap + 0x8u) & pm_mask));
                            fprintf(stderr, "    act[%d]=0x%08X type=%u data=0x%08X\n", ai, ap, tp, dp);
                        }
                    }
                }
            }
            uint32_t sp = active_context->r[1];
            uint8_t *p1 = (sp < 0x30000000u) ? read_pages[sp >> PAGE_SHIFT] : NULL;
            if (p1) {
                uint32_t pm_mask = PAGE_SIZE - 1u;
                int sid = (int)*(uint32_t *)(p1 + (sp & pm_mask));
                uint8_t *pm = read_pages[0x00400234u >> PAGE_SHIFT];
                uint32_t mgr = pm ? *(uint32_t *)(pm + (0x00400234u & pm_mask)) : 0;
                uint8_t *pt = (mgr && mgr < 0x30000000u) ? read_pages[(mgr + 0x1A4u) >> PAGE_SHIFT] : NULL;
                uint32_t tab = pt ? *(uint32_t *)(pt + ((mgr + 0x1A4u) & pm_mask)) : 0;
                uint8_t *ps = (tab && sid >= 0) ? read_pages[(tab + (uint32_t)sid * 4u) >> PAGE_SHIFT] : NULL;
                uint32_t sptr = ps ? *(uint32_t *)(ps + ((tab + (uint32_t)sid * 4u) & pm_mask)) : 0;
                uint8_t *pstr = (sptr && sptr < 0x30000000u) ? read_pages[sptr >> PAGE_SHIFT] : NULL;
                if (pstr) {
                    fprintf(stderr, "  fault str sid=%d: \"", sid);
                    for (int i = 0; i < 120; i++) {
                        uint8_t ch = read_pages[(sptr + (uint32_t)i) >> PAGE_SHIFT][(sptr + (uint32_t)i) & pm_mask];
                        if (!ch) break;
                        fputc((ch >= 32 && ch < 127) ? ch : '?', stderr);
                    }
                    fprintf(stderr, "\"\n");
                }
                /* Also dump any Format arg String handles nearby in r1..r1+0x40 */
                for (uint32_t off = 4; off <= 0x40; off += 4) {
                    uint32_t ap = sp + off;
                    uint8_t *pa = (ap < 0x30000000u) ? read_pages[ap >> PAGE_SHIFT] : NULL;
                    if (!pa) continue;
                    int asid = (int)*(uint32_t *)(pa + (ap & pm_mask));
                    if (asid <= 0 || asid >= 100000 || !tab) continue;
                    uint32_t te = tab + (uint32_t)asid * 4u;
                    uint8_t *pas = (te < 0x30000000u) ? read_pages[te >> PAGE_SHIFT] : NULL;
                    uint32_t aptr = pas ? *(uint32_t *)(pas + (te & pm_mask)) : 0;
                    uint8_t *pastr = (aptr && aptr < 0x30000000u) ? read_pages[aptr >> PAGE_SHIFT] : NULL;
                    if (pastr) {
                        fprintf(stderr, "  fault arg[+0x%x] sid=%d: \"", off, asid);
                        for (int i = 0; i < 80; i++) {
                            uint8_t ch = read_pages[(aptr + (uint32_t)i) >> PAGE_SHIFT][(aptr + (uint32_t)i) & pm_mask];
                            if (!ch) break;
                            fputc((ch >= 32 && ch < 127) ? ch : '?', stderr);
                        }
                        fprintf(stderr, "\"\n");
                    }
                }
            }
        }
        fail(write ? "write to unmapped memory" : "read from unmapped memory", address);
    }
    return page;
}

/* Guest pages need not be consecutive in the host address space. */
static void guest_copy_in(uint32_t dst, const uint8_t *src, size_t size) {
    while (size) {
        uint32_t off = dst & (PAGE_SIZE - 1u);
        uint32_t n = PAGE_SIZE - off;
        if (n > size) n = (uint32_t)size;
        uint8_t *page = page_for(dst, 1);
        if (hle_watch_on && hle_watch_addr > dst && hle_watch_addr - dst < n)
            page_for(hle_watch_addr, 1);
        memcpy(page + off, src, n);
        dst += n;
        src += n;
        size -= n;
    }
}

static void map_region(uint32_t base, const void *bytes, size_t size) {
    if (!size) return;
    uint32_t first = base >> PAGE_SHIFT;
    uint32_t last = (base + (uint32_t)size - 1) >> PAGE_SHIFT;
    if (!bytes && size >= (1u << 20)) {
        size_t pages = (size_t)(last - first + 1);
        uint8_t *block = calloc(pages, PAGE_SIZE);
        if (!block) fail("out of memory", base);
        for (uint32_t page = first; page <= last; page++) {
            if (!read_pages[page]) {
                uint8_t *p = block + (size_t)(page - first) * PAGE_SIZE;
                read_pages[page] = p;
                write_pages[page] = p;
            }
        }
        return;
    }
    for (uint32_t page = first; page <= last; page++) {
        if (!read_pages[page]) {
            uint8_t *fresh = calloc(PAGE_SIZE, 1);
            if (!fresh) fail("out of memory", base);
            read_pages[page] = fresh;
            write_pages[page] = fresh;
        }
    }
    if (bytes) guest_copy_in(base, bytes, size);
}

static inline uint32_t guest_read32(uint32_t address) {
    uint32_t off = address & (PAGE_SIZE - 1u);
    uint8_t *p = read_pages[address >> PAGE_SHIFT];
    if (__builtin_expect(p != NULL && off <= PAGE_SIZE - 4u, 1)) {
        uint32_t value;
        memcpy(&value, p + off, 4);
        return value;
    }
    uint32_t value = 0;
    for (int i = 0; i < 4; i++) value |= (uint32_t)page_for(address + i, 0)[(address + i) & (PAGE_SIZE - 1)] << (8 * i);
    return value;
}

static inline void guest_write32(uint32_t address, uint32_t value) {
    uint32_t off = address & (PAGE_SIZE - 1u);
    uint8_t *p = write_pages[address >> PAGE_SHIFT];
    if (__builtin_expect(p != NULL && off <= PAGE_SIZE - 4u && !hle_watch_on, 1)) {
        memcpy(p + off, &value, 4);
        return;
    }
    for (int i = 0; i < 4; i++) page_for(address + i, 1)[(address + i) & (PAGE_SIZE - 1)] = (uint8_t)(value >> (8 * i));
}

static uint8_t host_read8(Context *ctx, uint32_t address) {
    (void)ctx;
    uint8_t *p = read_pages[address >> PAGE_SHIFT];
    if (__builtin_expect(p != NULL, 1)) return p[address & (PAGE_SIZE - 1u)];
    return page_for(address, 0)[address & (PAGE_SIZE - 1)];
}

static uint16_t host_read16(Context *ctx, uint32_t address) {
    (void)ctx;
    uint32_t off = address & (PAGE_SIZE - 1u);
    uint8_t *p = read_pages[address >> PAGE_SHIFT];
    if (__builtin_expect(p != NULL && off <= PAGE_SIZE - 2u, 1)) {
        uint16_t value;
        memcpy(&value, p + off, 2);
        return value;
    }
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
    uint8_t *p = write_pages[address >> PAGE_SHIFT];
    if (__builtin_expect(p != NULL && !hle_watch_on, 1)) {
        p[address & (PAGE_SIZE - 1u)] = value;
        return;
    }
    page_for(address, 1)[address & (PAGE_SIZE - 1)] = value;
}

static void host_write16(Context *ctx, uint32_t address, uint16_t value) {
    (void)ctx;
    uint32_t off = address & (PAGE_SIZE - 1u);
    uint8_t *p = write_pages[address >> PAGE_SHIFT];
    if (__builtin_expect(p != NULL && off <= PAGE_SIZE - 2u && !hle_watch_on, 1)) {
        memcpy(p + off, &value, 2);
        return;
    }
    for (int i = 0; i < 2; i++) page_for(address + i, 1)[(address + i) & (PAGE_SIZE - 1)] = (uint8_t)(value >> (8 * i));
}

static void host_write32(Context *ctx, uint32_t address, uint32_t value) {
    (void)ctx;
    guest_write32(address, value);
}


static void import_return(Context *ctx);
static void hle_call_guest3(Context *ctx, uint32_t fn, uint32_t r0, uint32_t r1, uint32_t r2);
static void hle_call_guest(Context *ctx, uint32_t fn, uint32_t arg);
static uint32_t hle_input_device;
static uint32_t hle_display;
static uint32_t hle_config;
static uint32_t hle_backbuffer;
static uint32_t hle_audio_stream;
static uint32_t hle_audio_buffer;
static uint32_t hle_achievement_observer;
static uint32_t nga_audio_cb_obj;
static uint32_t nga_audio_pcm_addr;
static uint32_t nga_audio_bytes_written;
static int nga_audio_playing;
static int nga_audio_opened;
static int nga_audio_pending_open;
static int nga_audio_muted;
static int nga_fullscreen;
static int nga_keep_cam_dist = 1; /* 1=AUTO (preserve apparent camera distance when wider than 3:4), 0=OFF */
static float nga_cam_dist_scale = 1.0f;
static int nga_in_cam_pos_hook = 0;
static SDL_AudioStream *nga_sdl_audio;
static int nga_sdl_audio_failed;
static uint32_t hle_display_info;
static uint32_t hle_plugin_wrapper;
static uint32_t hle_plugin_file;
static uint8_t *hle_plugin_data;
static uint32_t hle_plugin_size;
static uint32_t hle_plugin_pos;
static uint32_t hle_save_file;
static FILE *hle_save_wfh;
static char hle_save_final_path[4096];
static char hle_save_tmp_path[4096];
static uint32_t hle_save_wbytes;
static uint8_t *hle_save_rbuf;
static uint32_t hle_save_rsize;
static uint32_t hle_save_rpos;
static char hle_save_rname[256];
uint32_t hle_load_scene = 0;
static unsigned hle_pump_total = 0;
static uint64_t hle_time_us;
static uint64_t nga_clock_base_ns;
static uint64_t nga_pause_offset_ns;
static uint64_t nga_next_tick_ns;
static int nga_floor_patched;

static int nga_realtime_clock(void) {
    static int inited = 0, enabled = 0;
    if (!inited) {
        inited = 1;
        const char *rt = getenv("NGA_REALTIME");
        const char *w = getenv("NGA_WINDOW");
        const char *hg = getenv("NGA_HEADLESS_GLES");
        if (rt && rt[0] && rt[0] != '0') {
            enabled = 1;
        } else {
            enabled = (w && w[0] && w[0] != '0') &&
                      !(hg && hg[0] && hg[0] != '0');
        }
    }
    return enabled;
}

static uint64_t nga_monotonic_ns(void) {
#if defined(_WIN32) || defined(__vita__)
    return (uint64_t)SDL_GetTicksNS();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static uint64_t nga_guest_time_us(void) {
    uint64_t now = nga_monotonic_ns();
    if (!nga_clock_base_ns) nga_clock_base_ns = now;
    uint64_t elapsed = (now > nga_clock_base_ns + nga_pause_offset_ns)
        ? (now - nga_clock_base_ns - nga_pause_offset_ns) : 0ull;
    return elapsed / 1000ull;
}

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

#ifdef NGA_NGAGE
/* The short edge is always 240. Allow the boot portrait and Vita landscape. */
#define NGA_MAX_FB_W 424u
#define NGA_MAX_FB_H 320u
#define NGA_MAX_FB_PIX (NGA_MAX_FB_W * 240u)
#else
#define NGA_MAX_FB_W 1440u
#define NGA_MAX_FB_H 960u
#define NGA_MAX_FB_PIX (720u * 960u)
#endif
static const uint32_t nga_res_widths[3]  = { 240u, 480u, 720u };
static const uint32_t nga_res_heights[3] = { 320u, 640u, 960u };
static int nga_res_mode = 0; /* 0=Original 240x320, 1=2x 480x640, 2=3x 720x960 */
static uint32_t nga_fb_w = 240u, nga_fb_h = 320u;
static int nga_filter_linear = 1; /* 0=Nearest (Crisp), 1=Linear (Smooth) */
static int nga_fps_mode = 0; /* 0=30 FPS (Orig), 1=60 FPS, 2=120 FPS, 3=VSync, 4=Uncapped */
static int nga_win_scale = 2; /* 2=480x640, 3=720x960, 4=960x1280 */
static int nga_menu_open = 0;
static int nga_menu_tab = 0; /* 0=GRAPHICS, 1=CHEATS, 2=CONTROLS */
static int nga_menu_cursor = 0;
static int nga_gfx_mode = 0; /* 0=MODERN, 1=ORIGINAL, 2=CUSTOM */
static int nga_menu_rebind_idx = -1; /* 0..5 while waiting for key/button press */
static int nga_cheat_all_levels = 0; /* 0=OFF, 1=ON (non-destructive) */
static int nga_cheat_inf_health = 0; /* 0=OFF, 1=ON (lives never decrease) */
static int nga_cheat_speed_mult = 10; /* 10..50 -> 1.0x..5.0x */
static int nga_cheat_jump_mult = 10;  /* 10..50 -> 1.0x..5.0x */
/* Custom keyboard (SDL_Scancode) and gamepad (SDL_GamepadButton) bindings:
   0=UP, 1=DOWN, 2=LEFT, 3=RIGHT, 4=JUMP, 5=CHANGE FORM */
static int nga_kb_bind[6] = {
    SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D,
    SDL_SCANCODE_SPACE, SDL_SCANCODE_C
};
static int nga_gp_bind[6] = {
    SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
    SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
    SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_WEST
};
static const uint32_t nga_bind_ngi_bits[6] = {
    0x00020000u, 0x00040000u, 0x00080000u, 0x00100000u,
    0x01000000u, 0x02000000u
};
static void nga_reset_default_binds(void) {
    nga_kb_bind[0] = SDL_SCANCODE_W;     nga_gp_bind[0] = SDL_GAMEPAD_BUTTON_DPAD_UP;
    nga_kb_bind[1] = SDL_SCANCODE_S;     nga_gp_bind[1] = SDL_GAMEPAD_BUTTON_DPAD_DOWN;
    nga_kb_bind[2] = SDL_SCANCODE_A;     nga_gp_bind[2] = SDL_GAMEPAD_BUTTON_DPAD_LEFT;
    nga_kb_bind[3] = SDL_SCANCODE_D;     nga_gp_bind[3] = SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
    nga_kb_bind[4] = SDL_SCANCODE_SPACE; nga_gp_bind[4] = SDL_GAMEPAD_BUTTON_SOUTH;
    nga_kb_bind[5] = SDL_SCANCODE_C;     nga_gp_bind[5] = SDL_GAMEPAD_BUTTON_WEST;
}
static const char *nga_gp_btn_name(int btn) {
    switch (btn) {
#ifdef NGA_RU
    case SDL_GAMEPAD_BUTTON_SOUTH: return "X";
    case SDL_GAMEPAD_BUTTON_EAST: return "КРУГ";
    case SDL_GAMEPAD_BUTTON_WEST: return "КВАДРАТ";
    case SDL_GAMEPAD_BUTTON_NORTH: return "ТРЕУГОЛЬНИК";
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "L";
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "R";
#elif defined(__vita__)
    case SDL_GAMEPAD_BUTTON_SOUTH: return "CROSS";
    case SDL_GAMEPAD_BUTTON_EAST: return "CIRCLE";
    case SDL_GAMEPAD_BUTTON_WEST: return "SQUARE";
    case SDL_GAMEPAD_BUTTON_NORTH: return "TRIANGLE";
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "L";
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "R";
#else
    case SDL_GAMEPAD_BUTTON_SOUTH: return "A";
    case SDL_GAMEPAD_BUTTON_EAST: return "B";
    case SDL_GAMEPAD_BUTTON_WEST: return "X";
    case SDL_GAMEPAD_BUTTON_NORTH: return "Y";
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "LB";
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "RB";
#endif
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return "L3";
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return "R3";
    case SDL_GAMEPAD_BUTTON_START: return "START";
#ifdef NGA_RU
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return "ВВЕРХ";
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "ВНИЗ";
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "ВЛЕВО";
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "ВПРАВО";
    default: return "КНОПКА";
#else
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return "UP";
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "DOWN";
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "LEFT";
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "RIGHT";
    default: return "BTN";
#endif
    }
}
static int nga_in_all_levels_hook = 0;
static int nga_in_death_scene_hook = 0;
static uint64_t nga_death_scene_frame = 0u;
static int32_t nga_locked_lives = -1;
static int nga_in_jump_hook = 0;
static int nga_in_inf_health_hook = 0;
static int nga_in_apply_force_hook = 0;
static int nga_in_speed_cap_hook = 0;

/* Touch controls state (Android + touchscreens) and Port Settings UI pointer hitboxes. */
typedef struct {
    int active;
    SDL_FingerID id;
    float x0, y0;
    float x, y;
    uint64_t t0_ns;
    int zone; /* 0=move_drag, 1=rot_left, 2=rot_right, 3=menu */
    int swiped;
} NgaTouchFinger;
static NgaTouchFinger nga_fingers[8];
static float nga_touch_ax = 0.0f, nga_touch_ay = 0.0f;
static float nga_touch_mag = 0.0f;
static int nga_touch_moving = 0;
static uint32_t nga_touch_dir_mask = 0u;
static uint32_t nga_touch_rot_mask = 0u;
static uint64_t nga_touch_jump_until_ns = 0u;
static uint64_t nga_touch_pulse_until_ns = 0u;
static uint32_t nga_touch_pulse_bit = 0u;
static uint64_t nga_last_tap_ns = 0u;
static float nga_last_tap_x = 0.0f, nga_last_tap_y = 0.0f;

static float nga_ui_px, nga_ui_py, nga_ui_pw, nga_ui_ph;
static float nga_ui_tab_y, nga_ui_tab_h, nga_ui_tab_x[3], nga_ui_tab_w;
static float nga_ui_row_y[10], nga_ui_row_h;
static int nga_ui_row_count;
static uint32_t nga_active_menu = 0u;
static uint64_t nga_active_menu_frame = 0u;
static int nga_touch_mode = 0; /* 0=TOUCH DRAG, 1=DUAL ANALOG, 2=GYRO TILT */
#ifdef __ANDROID__
static SDL_Sensor *nga_accel_sensor = NULL;
static float nga_gyro_g0[3] = {0.0f, 0.0f, 1.0f};
static float nga_gyro_gf[3] = {0.0f, 0.0f, 1.0f};
static int nga_gyro_calibrated = 0;
static float nga_rstick_ax = 0.0f; /* right virtual stick [-1..1] for DUAL ANALOG */
static float nga_gyro_turn_rate = 0.0f; /* proportional [-1..1] camera turn rate from gyro roll */
static int nga_touch_hud_hidden = 0; /* auto-hidden on gamepad input until screen touched */
#endif
/* Tunable Gyro parameters (persisted in port_settings.cfg, exposed in Android CONTROLS) */
static int nga_gyro_lr_deg   = 55;  /* tenths of deg for 100% L/R roll (default 5.5 deg) */
static int nga_gyro_fb_deg   = 100; /* tenths of deg for 100% F/B pitch (default 10.0 deg) */
static int nga_gyro_move_dz  = 18;  /* movement deadzone % (0..40) */
static int nga_gyro_turn_min = 15;  /* camera turn speed % right past turn deadzone (0..100) */
static int nga_gyro_turn_max = 78;  /* camera turn speed % at full L/R tilt (0..100) */
static int nga_gyro_turn_dz  = 22;  /* L/R tilt % before camera turning starts (0..70) */
static int nga_gyro_smooth   = 28;  /* LPF responsiveness % (10=heavy smooth, 100=raw) */
static int nga_last_input_is_gamepad = 0; /* tracks active input device for tutorial prompts */
static int nga_touch_mode_chosen = 0;     /* 1 after user picks control mode on Android */
#ifdef __ANDROID__
static int nga_ctrl_picker_open = 0;
static int nga_ctrl_picker_guide = 0;
static int nga_gameplay_frames_seen = 0;
static float nga_picker_card_x[3], nga_picker_card_y[3], nga_picker_card_w[3], nga_picker_card_h[3];
static float nga_guide_btn_x[2], nga_guide_btn_y[2], nga_guide_btn_w[2], nga_guide_btn_h[2];
#endif
static uint32_t nga_n3d_ctx = 0, nga_n3d_arg1 = 0, nga_n3d_arg2 = 0;
static uint32_t nga_render_ctx = 0;
static int gles_ready;
static int gles_enabled = 1;
static float gles_cam_err[3];
static float gles_obj_err[3];
static float gles_cam_R_flt[9];
static float gles_cam_T_flt[3];
static int32_t gles_cam_R_fix[9];
static int32_t gles_cam_T_fix[3];
static int gles_cam_err_valid;
static int gles_n3d_persp = 1;
static uint32_t gles_n3d_obj = 0;
static float gles_vp_cx, gles_vp_cy, gles_vp_focal;

static inline float nga_read_f32(uint32_t addr) {
    union { float f; uint32_t u; } v;
    v.u = guest_read32(addr);
    return v.f;
}
static inline void nga_write_f32(uint32_t addr, float val) {
    union { float f; uint32_t u; } v;
    v.f = val;
    guest_write32(addr, v.u);
}
static inline int32_t nr_mul16_round(int32_t a, int32_t b) {
    int64_t p = (int64_t)a * (int64_t)b;
    return (int32_t)((p >> 16) + ((p >> 15) & 1));
}
static float gles_active_focal = 200.0f;
static void gles_submit_2d_sprite(Context *ctx, uint32_t fb_addr, uint32_t fb_w, uint32_t fb_h);

static void hle_init(Harness *harness) {
    static const int idle[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_IDLE_PUMP };
    static const int simple[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE };
    static const int game_service[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_GAME_SERVICE_DONE };
    static const int achievement_manager[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_ACHIEVEMENT_SET_OBSERVER, CALL_ACHIEVEMENT_REPORT };
    static const int input[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_INPUT_COUNT, CALL_INPUT_STATUS, CALL_INPUT_CREATE_DEVICE };
    static const int keypad[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_KEYPAD_GET, CALL_NOOP, CALL_NOOP, CALL_KEYPAD_MAP };
    static const int display_manager[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_DISPLAY_CREATE };
    static const int display[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_CONFIG_COUNT, CALL_CONFIG_GET, CALL_WINDOW_CREATE, CALL_WINDOW_SIZE };
    static const int config[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_CONFIG_SIZE, CALL_CONFIG_FORMAT };
    static const int backbuffer_factory[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_BACKBUFFER_CREATE };
    static const int backbuffer[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_BACKBUFFER_GET_SIZE, CALL_BACKBUFFER_GET_FORMAT, CALL_NOOP, CALL_BACKBUFFER_GET_PIXELS, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_BACKBUFFER_INFO };
    static const int telephony[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_TELEPHONY_BIND };
    static const int save[] = {
        CALL_ADD_REF, CALL_RELEASE, CALL_RELEASE, CALL_NOOP, CALL_NOOP,
        CALL_SAVE_CREATE, CALL_SAVE_OPEN, CALL_SAVE_DELETE, CALL_SAVE_SIZE
    };
    static const int save_file_slots[21] = {
        CALL_ADD_REF, CALL_SAVE_FILE_CLOSE, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_SAVE_FILE_READ, CALL_NOOP,
        CALL_NOOP, CALL_SAVE_FILE_WRITE, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_SAVE_FILE_CLOSE
    };
    static const int audio[] = { CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_AUDIO_CREATE_STREAM };
    static const int audio_stream[] = {
        CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_AUDIO_INFO, CALL_AUDIO_STREAM_SET_FORMAT,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_AUDIO_STREAM_START, CALL_AUDIO_STREAM_STOP, CALL_AUDIO_STREAM_PLAY, CALL_AUDIO_STREAM_PAUSE
    };
    static const int audio_buffer[] = {
        CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_AUDIO_STREAM_SET_FORMAT,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_AUDIO_BUF_LOCK, CALL_NOOP, CALL_AUDIO_BUF_UNLOCK
    };
#define OBJECT(id, slots) make_hle_object(harness, id, slots, sizeof(slots) / sizeof(slots[0]))
    OBJECT(0x101, idle);
    OBJECT(0x501, simple);
    OBJECT(0x601, input);
    OBJECT(0x602, simple);
    OBJECT(0x603, keypad);
    OBJECT(0xa01, display_manager);
    OBJECT(0x701, backbuffer_factory);
    OBJECT(0x1000601, game_service);
    OBJECT(0x1000501, achievement_manager);
    OBJECT(0x1000631, simple);
    OBJECT(0x305, telephony);
    OBJECT(0x1000401, save);
    OBJECT(0x801, audio);
    hle_input_device = OBJECT(0x601, simple);
    hle_display = OBJECT(0xa01, display);
    hle_config = OBJECT(0xa01, config);
    hle_backbuffer = OBJECT(0x701, backbuffer);
    hle_audio_stream = OBJECT(0x801, audio_stream);
    hle_audio_buffer = OBJECT(0x801, audio_buffer);
    nga_audio_pcm_addr = hle_alloc(harness, 0x1000u);
    {
        const char *ew = getenv("NGA_WIN_W"), *eh = getenv("NGA_WIN_H");
        if (ew && eh && atoi(ew) >= 160 && atoi(eh) >= 160) {
            int ww = atoi(ew), wh = atoi(eh);
            uint32_t lw, lh;
            if (ww >= wh) { lh = 240u; lw = (uint32_t)((240.0 * (double)ww / (double)wh) + 0.5); }
            else          { lw = 240u; lh = (uint32_t)((240.0 * (double)wh / (double)ww) + 0.5); }
            lw = (lw + 1u) & ~1u; lh = (lh + 1u) & ~1u;
            if (lw > NGA_MAX_FB_W) lw = NGA_MAX_FB_W;
            if (lh > NGA_MAX_FB_H) lh = NGA_MAX_FB_H;
            nga_fb_w = lw; nga_fb_h = lh;
        }
    }
    hle_display_info = HLE_OBJECT_BASE + 0x3000;
    guest_write32(hle_display_info, 0);
    guest_write32(hle_display_info + 4, nga_fb_w);
    guest_write32(hle_display_info + 8, nga_fb_h);
    guest_write32(hle_display_info + 12, 0);
    static const int plugin_fs[21] = {
        CALL_NOOP, CALL_ADD_REF, CALL_RELEASE, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP, CALL_NOOP,
        CALL_PLUGIN_SIZE, CALL_NOOP, CALL_PLUGIN_LICENSE_STATE, CALL_PLUGIN_OPEN,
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
    hle_save_file = make_hle_object(harness, 0x1000402, save_file_slots, 21);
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
static uint32_t hle_sys;
static void call_idle_pump(Context *ctx) {
    uint32_t sys = ctx->r[10];
    if (sys && host_read8(ctx, sys + 0x18) != 0) {
        hle_sys = sys;
        /* Populate N-Gage GameA (Jump = 0x01000000) and GameB (Form Change = 0x02000000)
           across all 4 orientation slots so FUN_00036284 maps keys[5]=0x50 and keys[6]=0x51
           instead of mapping both to 0x50 when uninitialized. */
        if (guest_read32(sys + 0x2Cu) == 0u || guest_read32(sys + 0x3Cu) == 0u) {
            for (uint32_t o = 0; o < 4u; o++) {
                guest_write32(sys + 0x2Cu + o * 4u, 0x01000000u);
                guest_write32(sys + 0x3Cu + o * 4u, 0x02000000u);
            }
        }
    }
    if (sys && host_read8(ctx, sys + 0x18) != 0 && host_read8(ctx, sys + 0x19) == 0) {
        if (guest_read32(sys + 0x20)) {
            if (getenv("HLE_TRACE")) fprintf(stderr, "focus gained sys=0x%08X app=0x%08X\n", sys, guest_read32(sys + 0x20));
            hle_call_guest(ctx, 0x0005B630u, sys);
        }
        if (host_read8(ctx, sys + 0x19) == 0) host_write8(ctx, sys + 0x19, 1);
    }
    if (sys && host_read8(ctx, sys + 0x18) != 0 && host_read8(ctx, sys + 0x1A) != 0) {
        /* N-Gage Arena overlay (0x4000101) is unavailable offline; clear its
           overlay-active flags (+0x1A/+0x1B) so score-level completion and
           Arena menu actions return cleanly instead of stalling at 0x00059D50. */
        host_write8(ctx, sys + 0x1A, 0);
        host_write8(ctx, sys + 0x1B, 0);
    }
    ctx->r[0] = 0;
}
static void call_input_count(Context *ctx) {    { static int n = 0; if (getenv("HLE_INPUT_TRACE") && (++n <= 5 || (n % 500000) == 0)) fprintf(stderr, "input_count #%d\n", n); }
 ctx->r[0] = 1; }
static void call_input_status(Context *ctx) {
    { static int n = 0; if (getenv("HLE_INPUT_TRACE") && (++n <= 5 || (n % 500000) == 0)) fprintf(stderr, "input_status #%d r1=0x%08X r2=0x%08X\n", n, ctx->r[1], ctx->r[2]); }
    { static unsigned n = 0; if (getenv("HLE_INPUT_TRACE") && (++n <= 3 || n % 200000 == 0)) fprintf(stderr, "input_status #%u r1=0x%08X r2=0x%08X\n", n, ctx->r[1], ctx->r[2]); }
    if (ctx->r[1] == 0 && ctx->r[2]) guest_write32(ctx->r[2], 1);
    ctx->r[0] = ctx->r[1] == 0 ? 0 : 0xffffffffu;
}

static void call_input_create_device(Context *ctx) {
    if (ctx->r[1] == 0 && ctx->r[2]) guest_write32(ctx->r[2], hle_input_device);
    ctx->r[0] = ctx->r[1] == 0 ? 0 : 0xffffffffu;
}
static void call_keypad_get(Context *ctx) {
    { static int n = 0; if (getenv("HLE_INPUT_TRACE") && (++n <= 5 || (n % 500000) == 0)) fprintf(stderr, "keypad_get #%d r1=0x%08X r2=0x%08X r3=0x%08X lr=0x%08X\n", n, ctx->r[1], ctx->r[2], ctx->r[3], ctx->r[14]); }
    { static unsigned n = 0; if (getenv("HLE_INPUT_TRACE") && (++n <= 3 || n % 200000 == 0)) fprintf(stderr, "keypad_get #%u r1=0x%08X r2=0x%08X r3=0x%08X\n", n, ctx->r[1], ctx->r[2], ctx->r[3]); }
    if (ctx->r[2]) guest_write32(ctx->r[2], 0);
    if (ctx->r[3]) guest_write32(ctx->r[3], 0);
    ctx->r[0] = 0;
}

static void call_keypad_map(Context *ctx) {
    uint32_t key = ctx->r[1];
    ctx->r[0] = (key == 0x1000u) ? 9u : (key == 0x2000u) ? 10u : 0u;
}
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
    if (ctx->r[0]) { guest_write32(ctx->r[0], nga_fb_w); guest_write32(ctx->r[0] + 4, nga_fb_h); }
    ctx->r[0] = 0;
}
static void call_config_format(Context *ctx) { ctx->r[0] = 0x10010; }
static void call_window_create(Context *ctx) {
    if (ctx->r[2]) guest_write32(ctx->r[2], hle_backbuffer);
    ctx->r[0] = 0;
}
static void call_window_size(Context *ctx) {
    if (ctx->r[1]) guest_write32(ctx->r[1], nga_fb_w);
    if (ctx->r[2]) guest_write32(ctx->r[2], nga_fb_h);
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
    if (ctx->r[0]) { guest_write32(ctx->r[0], nga_fb_w); guest_write32(ctx->r[0] + 4, nga_fb_h); }
    ctx->r[0] = 0;
}
/* Backbuffer slot +0x18 (index 6): pixel format query. FUN_000BC2F0 accepts
   0x4010/0x8010/0x10010/0x40020; 0x10010 matches our config format
   (RGB565). A 0 here took the failure path, so the N3D pixel buffers were
   never allocated or bound (N3D_Context+0x38 stayed NULL). */
static void call_backbuffer_get_format(Context *ctx) { ctx->r[0] = 0x10010; }
/* Backbuffer slot +0x20 (index 8): pixel pointer query. FUN_000BC43C stores
   the result in wrapper+0x14, later copied to N3D_Context+0x38 (the 2D blit
   destination). A 0 here faulted the first draw at FUN_0003D22C. Allocate
   for the maximum supported resolution so live resolution switches are safe. */
static uint32_t hle_framebuffer;
static void call_backbuffer_get_pixels(Context *ctx) {
    if (!hle_framebuffer) hle_framebuffer = hle_alloc((Harness *)ctx->user, NGA_MAX_FB_PIX * 2u);
    ctx->r[0] = hle_framebuffer;
    { static int n = 0; if (getenv("HLE_FB_TRACE") && n++ < 3) fprintf(stderr, "fb addr=0x%08X\n", hle_framebuffer); }
}
/* Dev-only framebuffer dump (NGA_DUMP_FB=N: write tmp/fb-N.png on entry
   to the Nth 2D blit, so blits 1..N-1 are complete in the buffer).
   All screenshot output goes under tmp/fb-seq/.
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
    uint32_t w = nga_fb_w, h = nga_fb_h;
    uint8_t ihdr[13] = {
        (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
        (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h,
        8, 2, 0, 0, 0
    };
    fb_chunk(f, "IHDR", ihdr, 13);
    /* zlib stream: header + stored blocks (max 65535 bytes each) + adler32. */
    uint8_t zhead[2] = { 0x78, 0x01 };
    size_t stride = (size_t)w * 3u + 1u;
    size_t raw = stride * (size_t)h;
    size_t nblocks = (raw + 65535 - 1) / 65535;
    size_t zlen = 2 + nblocks * 5 + raw + 4;
    uint8_t *rawbuf = malloc(raw);
    uint8_t *z = malloc(zlen);
    if (!rawbuf || !z) { free(rawbuf); free(z); fclose(f); return; }
    for (uint32_t y = 0; y < h; y++) {
        rawbuf[y * stride] = 0;
        for (uint32_t x = 0; x < w; x++) {
            uint32_t px = hle_framebuffer + (y * w + x) * 2u;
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
    snprintf(path, sizeof(path), "tmp/fb-seq/fb-%d.png", frame_no);
    nga_mkdir_one("tmp/fb-seq");
    dump_framebuffer_png_to(ctx, path);
}
static void call_telephony_bind(Context *ctx) {
    if (ctx->r[1]) for (int i = 0; i < 32; i++) host_write8(ctx, ctx->r[1] + (uint32_t)i, 0);
    ctx->r[0] = 0;
}
static uint32_t read_guest_path(Context *ctx, uint32_t address, char *out, size_t cap);

static int nga_mkdirs(const char *dir) {
    char tmp[4096];
    size_t len = strlen(dir);
    if (len == 0 || len >= sizeof(tmp)) return -1;
    memcpy(tmp, dir, len + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = 0;
#ifdef _WIN32
            if (!(p == tmp + 2 && tmp[1] == ':'))
#endif
            if (nga_mkdir_one(tmp) != 0 && errno != EEXIST) return -1;
            *p = saved;
        }
    }
    if (nga_mkdir_one(tmp) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int nga_resolve_save_path(Context *ctx, uint32_t name_addr, char *out, size_t out_cap, char *leaf_out, size_t leaf_cap) {
    const char *dis = getenv("NGA_SAVE_DISABLE");
    if (dis && dis[0] && dis[0] != '0') return 0;

    char raw[512];
    if (!read_guest_path(ctx, name_addr, raw, sizeof(raw))) return 0;
    const char *base = raw;
    for (const char *p = raw; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') base = p + 1;

    char leaf[128];
    size_t n = 0;
    for (const char *p = base; *p && n + 1 < sizeof(leaf); p++) {
        unsigned char c = (unsigned char)*p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
            leaf[n++] = (char)c;
        }
    }
    if (n == 0) { strcpy(leaf, "default"); n = 7; }
    else leaf[n] = 0;
    if (leaf_out && leaf_cap > 0) {
        snprintf(leaf_out, leaf_cap, "%s", leaf);
    }

    char dir[3072];
    const char *env_dir = getenv("NGA_SAVE_DIR");
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    const char *appdata = getenv("APPDATA");
    if (env_dir && env_dir[0]) {
        snprintf(dir, sizeof(dir), "%s", env_dir);
    } else if (xdg && xdg[0]) {
        snprintf(dir, sizeof(dir), "%s/bounce-boing-voyage/saves", xdg);
    } else if (home && home[0]) {
        snprintf(dir, sizeof(dir), "%s/.local/share/bounce-boing-voyage/saves", home);
    } else if (appdata && appdata[0]) {
        snprintf(dir, sizeof(dir), "%s/BounceBoingTouchVoyage/saves", appdata);
    } else {
        snprintf(dir, sizeof(dir), "saves");
    }
    if (nga_mkdirs(dir) != 0) return 0;
    snprintf(out, out_cap, "%s/%s.sav", dir, leaf);
    return 1;
}

static void hle_save_close_active(void) {
    if (hle_save_wfh) {
        int ok = (fflush(hle_save_wfh) == 0);
        if (fclose(hle_save_wfh) != 0) ok = 0;
        hle_save_wfh = NULL;
        if (ok && hle_save_tmp_path[0] && hle_save_final_path[0]) {
            if (nga_replace_file(hle_save_tmp_path, hle_save_final_path) == 0) {
                nga_logf("save: wrote \"%s\" (%u bytes)", hle_save_final_path, hle_save_wbytes);
            } else {
                nga_logf("save: rename failed \"%s\" -> \"%s\" (errno=%d)", hle_save_tmp_path, hle_save_final_path, errno);
                remove(hle_save_tmp_path);
            }
        } else if (hle_save_tmp_path[0]) {
            remove(hle_save_tmp_path);
        }
        hle_save_tmp_path[0] = 0;
        hle_save_final_path[0] = 0;
        hle_save_wbytes = 0;
    }
    if (hle_save_rbuf) {
        free(hle_save_rbuf);
        hle_save_rbuf = NULL;
        hle_save_rsize = 0;
        hle_save_rpos = 0;
        hle_save_rname[0] = 0;
    }
}

static void call_save_delete(Context *ctx) {
    char path[4096];
    if (nga_resolve_save_path(ctx, ctx->r[1], path, sizeof(path), NULL, 0)) {
        unlink(path);
    }
    ctx->r[0] = 0;
}

static uint32_t nga_get_settings_ptr(void);
static int nga_all_forms_spoofed = 0;
static uint32_t nga_all_forms_orig_norm = 0u;

static void call_save_create(Context *ctx) {
    hle_save_close_active();
    char path[4096], leaf[128];
    if (!nga_resolve_save_path(ctx, ctx->r[1], path, sizeof(path), leaf, sizeof(leaf))) {
        ctx->r[0] = 1;
        return;
    }
    if (nga_all_forms_spoofed && strcmp(leaf, "settings") == 0) {
        uint32_t settings = nga_get_settings_ptr();
        if (settings && guest_read32(settings + 0x90u) >= 12u) {
            guest_write32(settings + 0x90u, nga_all_forms_orig_norm);
        }
        nga_all_forms_spoofed = 0;
    }
    snprintf(hle_save_final_path, sizeof(hle_save_final_path), "%s", path);
    snprintf(hle_save_tmp_path, sizeof(hle_save_tmp_path), "%s.tmp", path);
    hle_save_wfh = fopen(hle_save_tmp_path, "wb");
    if (!hle_save_wfh) {
        nga_logf("save: create failed \"%s\" (errno=%d)", hle_save_tmp_path, errno);
        hle_save_tmp_path[0] = 0;
        hle_save_final_path[0] = 0;
        ctx->r[0] = 1;
        return;
    }
    hle_save_wbytes = 0;
    if (ctx->r[3]) guest_write32(ctx->r[3], hle_save_file);
    ctx->r[0] = 0;
}

static void call_save_open(Context *ctx) {
    hle_save_close_active();
    char path[4096], leaf[128];
    if (!nga_resolve_save_path(ctx, ctx->r[1], path, sizeof(path), leaf, sizeof(leaf))) {
        ctx->r[0] = 1;
        return;
    }
    FILE *fh = fopen(path, "rb");
    if (!fh) {
        ctx->r[0] = 1;
        return;
    }
    if (fseek(fh, 0, SEEK_END) != 0) { fclose(fh); ctx->r[0] = 1; return; }
    long sz = ftell(fh);
    if (sz < 0 || sz > 16 * 1024 * 1024) { fclose(fh); ctx->r[0] = 1; return; }
    rewind(fh);
    uint8_t *buf = (uint8_t *)malloc(sz > 0 ? (size_t)sz : 1u);
    if (!buf) { fclose(fh); ctx->r[0] = 1; return; }
    if (sz > 0 && fread(buf, 1, (size_t)sz, fh) != (size_t)sz) {
        free(buf); fclose(fh); ctx->r[0] = 1; return;
    }
    fclose(fh);
    hle_save_rbuf = buf;
    hle_save_rsize = (uint32_t)sz;
    hle_save_rpos = 0;
    snprintf(hle_save_rname, sizeof(hle_save_rname), "%s", leaf);
    nga_logf("save: opened \"%s\" (%u bytes)", path, hle_save_rsize);
    if (ctx->r[3]) guest_write32(ctx->r[3], hle_save_file);
    ctx->r[0] = 0;
}

static void call_save_size(Context *ctx) {
    char path[4096];
    if (!nga_resolve_save_path(ctx, ctx->r[1], path, sizeof(path), NULL, 0)) {
        if (ctx->r[2]) guest_write32(ctx->r[2], 0);
        ctx->r[0] = 1;
        return;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        if (ctx->r[2]) guest_write32(ctx->r[2], 0);
        ctx->r[0] = 1;
        return;
    }
    if (ctx->r[2]) guest_write32(ctx->r[2], (uint32_t)st.st_size);
    ctx->r[0] = 0;
}

static void call_save_file_read(Context *ctx) {
    uint32_t dst = ctx->r[1], len_ptr = ctx->r[2];
    if (!hle_save_rbuf || !dst || !len_ptr) { ctx->r[0] = 1; return; }
    uint32_t want = guest_read32(len_ptr);
    uint32_t avail = (hle_save_rpos <= hle_save_rsize) ? (hle_save_rsize - hle_save_rpos) : 0u;
    uint32_t n = want < avail ? want : avail;
    for (uint32_t i = 0; i < n; i++) {
        host_write8(ctx, dst + i, hle_save_rbuf[hle_save_rpos + i]);
    }
    hle_save_rpos += n;
    guest_write32(len_ptr, n);
    ctx->r[0] = 0;
}

static void call_save_file_write(Context *ctx) {
    uint32_t src = ctx->r[1], len = ctx->r[2];
    if (!hle_save_wfh || (!src && len > 0)) { ctx->r[0] = 1; return; }
    uint8_t chunk[1024];
    uint32_t done = 0;
    while (done < len) {
        uint32_t n = (len - done) > sizeof(chunk) ? (uint32_t)sizeof(chunk) : (len - done);
        for (uint32_t i = 0; i < n; i++) chunk[i] = host_read8(ctx, src + done + i);
        if (fwrite(chunk, 1, n, hle_save_wfh) != n) { ctx->r[0] = 1; return; }
        done += n;
    }
    hle_save_wbytes += len;
    ctx->r[0] = 0;
}

static void call_save_file_close(Context *ctx) {
    hle_save_close_active();
    ctx->r[0] = 0;
}
static void nga_audio_ensure(void) {
    static int mute_env_checked = 0;
    if (!mute_env_checked) {
        mute_env_checked = 1;
        const char *me = getenv("NGA_MUTE");
        const char *hg = getenv("NGA_HEADLESS_GLES");
        if ((me && me[0] && me[0] != '0') || (hg && hg[0] && hg[0] != '0')) {
            nga_audio_muted = 1;
        }
    }
    if (nga_audio_muted || nga_sdl_audio || nga_sdl_audio_failed) return;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        fprintf(stderr, "sdl-audio: init failed (%s), continuing muted\n", SDL_GetError());
        nga_sdl_audio_failed = 1;
        return;
    }
    SDL_AudioSpec spec = { SDL_AUDIO_S16, 1, 8000 };
    nga_sdl_audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!nga_sdl_audio) {
        nga_logf("audio: could not open 8 kHz mono PCM output");
        fprintf(stderr, "sdl-audio: open failed (%s), continuing muted\n", SDL_GetError());
        nga_sdl_audio_failed = 1;
        return;
    }
    SDL_ResumeAudioStreamDevice(nga_sdl_audio);
    nga_logf("audio: 8000 Hz mono S16 playback ready");
    fprintf(stderr, "sdl-audio: 8000 Hz mono S16 playback ready\n");
}

static void call_audio_create_stream(Context *ctx) {
    if (ctx->r[2] >= 0x10000000u && ctx->r[2] < 0x30000000u)
        guest_write32(ctx->r[2], hle_audio_stream);
    if (ctx->r[3] >= 0x20000000u && ctx->r[3] < 0x30000000u)
        nga_audio_cb_obj = ctx->r[3];
    ctx->r[0] = 0;
}
static void call_audio_info(Context *ctx) {
    /* Called as AudioFormat GetFormat(out_struct, stream) where r0=out_struct, r1=stream. */
    if (ctx->r[0] >= 0x10000000u && ctx->r[0] < 0x30000000u) {
        guest_write32(ctx->r[0] + 0u, 8000u);
        guest_write32(ctx->r[0] + 4u, 8000u);
        guest_write32(ctx->r[0] + 8u, 1u);
        guest_write32(ctx->r[0] + 12u, 1u);
        guest_write32(ctx->r[0] + 16u, 2u);
    }
    ctx->r[0] = 0;
}
static void call_audio_stream_set_format(Context *ctx) { ctx->r[0] = 0; }
static void call_audio_stream_start(Context *ctx) {
    /* vtable[13] (0x34): Open() — schedule async event=0 callback after caller finishes updating flags. */
    nga_audio_pending_open = 1;
    ctx->r[0] = 0;
}
static void call_audio_stream_play(Context *ctx) {
    /* vtable[15] (0x3C): Play() / Resume() */
    nga_audio_playing = 1;
    if (nga_sdl_audio && !nga_audio_muted) SDL_ResumeAudioStreamDevice(nga_sdl_audio);
    ctx->r[0] = 0;
}
static void call_audio_stream_stop(Context *ctx) {
    /* vtable[14] (0x38): Close() */
    nga_audio_playing = 0;
    nga_audio_opened = 0;
    nga_audio_pending_open = 0;
    if (nga_sdl_audio) SDL_PauseAudioStreamDevice(nga_sdl_audio);
    ctx->r[0] = 0;
}
static void call_audio_stream_pause(Context *ctx) {
    /* vtable[16] (0x40): Stop() / Pause() */
    nga_audio_playing = 0;
    if (nga_sdl_audio) SDL_PauseAudioStreamDevice(nga_sdl_audio);
    ctx->r[0] = 0;
}
static void call_audio_buf_lock(Context *ctx) {
    if (ctx->r[1] >= 0x10000000u && ctx->r[1] < 0x30000000u)
        guest_write32(ctx->r[1], nga_audio_pcm_addr);
    if (ctx->r[2] >= 0x10000000u && ctx->r[2] < 0x30000000u)
        guest_write32(ctx->r[2], 0x300u);
    ctx->r[0] = 0;
}
static void call_audio_buf_unlock(Context *ctx) {
    nga_audio_bytes_written = ctx->r[1];
    ctx->r[0] = 0;
}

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

static void hle_call_guest3(Context *ctx, uint32_t fn, uint32_t r0, uint32_t r1, uint32_t r2) {
    if (!fn) return;
    uint32_t saved[16];
    memcpy(saved, ctx->r, sizeof(saved));
    uint8_t n = ctx->n, z = ctx->z, c = ctx->c, v = ctx->v, thumb = ctx->thumb, exit = (uint8_t)ctx->exit;
    int32_t budget = ctx->budget;
    ctx->r[0] = r0;
    ctx->r[1] = r1;
    ctx->r[2] = r2;
    ctx->r[14] = RETURN_SENTINEL;
    ctx->r[15] = fn & ~1u;
    ctx->thumb = (uint8_t)(fn & 1);
    ctx->exit = EXIT_NONE;
    ctx->budget = 2147483647;
    Code code = ctx->host->lookup(ctx, fn | (fn & 1));
    int32_t before = ctx->budget;
    /* Nested guest work (ctors, and especially the loader thread) runs with
       its own full budget so an almost-empty outer budget never interrupts it.
       If it still hits EXIT_BUDGET deep in a call chain, the host C stack
       unwinds and each resumed leaf returns with EXIT_NONE and r15 set to
       its guest caller; keep re-dispatching via r15 until RETURN_SENTINEL
       (matching main()), or the loader thread silently aborts without setting
       its completion flag (+0x9B) and hangs the game on level transitions. */
    int refills = 0;
    long iter = 0;
    while (code) {
        code(ctx);
        if (ctx->exit == EXIT_BUDGET && refills < 64) {
            refills++;
            if (getenv("HLE_THREAD_TRACE"))
                fprintf(stderr, "guest-call refill fn=0x%08X pc=0x%08X\n", fn, ctx->r[15]);
            ctx->budget = 2147483647;
            ctx->exit = EXIT_NONE;
        } else if (ctx->exit == EXIT_NONE && ctx->r[15] != RETURN_SENTINEL && iter < 1000000) {
            iter++;
        } else {
            break;
        }
        uint32_t key = (ctx->r[15] & ~1u) | ctx->thumb;
        code = ctx->host->lookup(ctx, key);
        if (!code) { ctx->exit = EXIT_UNWIND; break; }
    }
    if (getenv("HLE_CTOR_TRACE")) fprintf(stderr, "ctor fn=0x%08X budget %d -> %d\n", fn, before, ctx->budget);
    if (ctx->exit != EXIT_NONE) {
        if (ctx->exit == EXIT_UNWIND || ctx->exit == EXIT_BUDGET || getenv("HLE_THREAD_TRACE"))
            fprintf(stderr, "WARN: guest-call fn=0x%08X exit=%u r15=0x%08X lr=0x%08X budget %d -> %d\n",
                    fn, ctx->exit, ctx->r[15], ctx->r[14], before, ctx->budget);
    }
    memcpy(ctx->r, saved, sizeof(saved));
    ctx->n = n; ctx->z = z; ctx->c = c; ctx->v = v;
    ctx->thumb = thumb; ctx->exit = exit; ctx->budget = budget;
}

static void hle_call_guest(Context *ctx, uint32_t fn, uint32_t arg) {
    hle_call_guest3(ctx, fn, arg, 0u, 0u);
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
    const char *test_lvl = getenv("NGA_TEST_LEVEL");
    if (test_lvl && *test_lvl &&
        (strcmp(leaf, "skybean_level01.hgr") == 0 || strcmp(leaf, "skybean_level02.hgr") == 0)) {
        snprintf(leaf, sizeof(leaf), "%s", test_lvl);
        n = strlen(leaf);
    }
#ifdef NGA_NGAGE
    /* Size queries on unmodified assets need no allocation or storage I/O. */
    if (!data_out && ng_raw_size(leaf, size_out)) return 1;
    size_t size;
    uint8_t *data = ng_read(leaf, &size);
    if (!data && ((n >= 4 && !strcmp(leaf + n - 4, ".tga")) || !strchr(leaf, '.'))) {
        char ntx[264];
        snprintf(ntx, sizeof(ntx), "%.*s.ntx", (int)(strchr(leaf, '.') ? n - 4 : n), leaf);
        data = ng_read(ntx, &size);
    }
    if (!data) return 0;
    if (!strcmp(leaf, "bottom_middle.ntx") && size > 12) memset(data + 12, 0, size - 12);
    if (data_out) *data_out = data; else free(data);
    *size_out = (uint32_t)size;
    return 1;
#else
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
        if (strcmp(leaf, "bottom_middle.ntx") == 0 && size > 12) {
            /* Hide the bottom-center menu strip in-memory without altering assets. */
            memset(data + 12, 0, (size_t)size - 12);
        }
        if (data_out) *data_out = data; else free(data);
        *size_out = (uint32_t)size;
        return 1;
    }
    return 0;
#endif
}

static void call_plugin_size(Context *ctx) {
    uint32_t size = 0;
    if (load_guest_asset(ctx, ctx->r[1], NULL, &size)) {
        if (ctx->r[2]) guest_write32(ctx->r[2], size);
        ctx->r[0] = 0;
    } else {
        ctx->r[0] = 0xffffffffu;
    }
}

static void call_plugin_license_state(Context *ctx) {
    if (ctx->r[2]) guest_write32(ctx->r[2], 2u); /* 2 = full licensed version */
    ctx->r[0] = 0;
}

static void call_plugin_open(Context *ctx) {
    uint8_t *data = NULL;
    uint32_t size = 0;
    if (getenv("HLE_PLUGIN_TRACE")) { char pbuf[256]; uint32_t n = read_guest_path(ctx, ctx->r[1], pbuf, sizeof(pbuf)); fprintf(stderr, "open cb pathlen=%u path=\"%s\" r1=0x%08X r2=0x%08X lr=0x%08X\n", n, pbuf, ctx->r[1], ctx->r[2], ctx->r[14]); }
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
    if (getenv("HLE_PLUGIN_TRACE")) fprintf(stderr, "seek r0=0x%08X r1=%u pos=%u size=%u lr=0x%08X\n", ctx->r[0], ctx->r[1], hle_plugin_pos, hle_plugin_size, ctx->r[14]);
    hle_plugin_pos = ctx->r[1];
    if (hle_plugin_pos > hle_plugin_size) hle_plugin_pos = hle_plugin_size;
    ctx->r[0] = 0;
}

static void call_plugin_file_read(Context *ctx) {
    uint32_t count = ctx->r[2];
    uint32_t left = hle_plugin_size - hle_plugin_pos;
    if (count > left) count = left;
    if (ctx->r[1] && count) guest_copy_in(ctx->r[1], hle_plugin_data + hle_plugin_pos, count);
    hle_plugin_pos += count;
    ctx->r[0] = count;
}

static void call_plugin_file_read_stream(Context *ctx) {
    if (!ctx->r[2]) { ctx->r[0] = 0xffffffffu; return; }
    uint32_t count = guest_read32(ctx->r[2]);
    if (getenv("HLE_PLUGIN_TRACE")) fprintf(stderr, "read-stream want=%u pos=%u size=%u r1=0x%08X\n", count, hle_plugin_pos, hle_plugin_size, ctx->r[1]);
    uint32_t left = hle_plugin_size - hle_plugin_pos;
    if (count > left) count = left;
    if (ctx->r[1] && count) guest_copy_in(ctx->r[1], hle_plugin_data + hle_plugin_pos, count);
    hle_plugin_pos += count;
    guest_write32(ctx->r[2], count);
    ctx->r[0] = 0;
}

static void call_plugin_file_close(Context *ctx) { ctx->r[0] = 0; }

/* Game-service async completion (id 0x1000601, slot 11/+0x2C). The game
   starts the op then sleep-polls [DAT+0x1C] (f_000300FC case 2). The real
   service runs elsewhere; synchronously mark its completion flag so the
   single-threaded run proceeds. r1 is DAT+0x14 (or 0); the flag is at
   DAT+0x1C = r1+8. If the op ever carries result data the 0x1E path needs,
   this will have to grow a real implementation. */
static void call_game_service_done(Context *ctx) {
    if (ctx->r[1]) guest_write32(ctx->r[1] + 8u, 1);
    ctx->r[0] = 0;
}

/* N-Gage 2.0 Achievement Manager (id 0x1000501):
   - slot 5 (+0x14): SetObserver(mgr, IAchievementObserver *obs)
   - slot 6 (+0x18): ReportAchievement(mgr, uint32_t id)
   f_00008748 calls ReportAchievement then spins in while (!this->m_done)
   m_runtime->Idle(25, 1) waiting for obs->OnAchievementReported(id, status)
   (slot 0 of obs's vtable, thunk 0x000089B4 -> 0x000089A4). Invoke the
   observer callback synchronously with status=0 (success) so reporting any
   score/land achievement completes immediately instead of deadlocking at
   100% CPU on level completion. */
static void call_achievement_set_observer(Context *ctx) {
    hle_achievement_observer = ctx->r[1];
    ctx->r[0] = 0;
}

static void call_achievement_report(Context *ctx) {
    uint32_t ach_id = ctx->r[1];
    if (hle_achievement_observer >= 0x20000000u && hle_achievement_observer < 0x30000000u) {
        uint32_t vtbl = guest_read32(hle_achievement_observer);
        uint32_t cb = (vtbl >= 0x8000u && vtbl < 0x100000u) ? guest_read32(vtbl) : 0u;
        if (cb >= 0x8000u && cb < 0x100000u) {
            hle_call_guest3(ctx, cb, hle_achievement_observer, ach_id, 0u);
        }
    }
    ctx->r[0] = 0;
}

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
    case CALL_SAVE_CREATE: call_save_create(ctx); break;
    case CALL_SAVE_OPEN: call_save_open(ctx); break;
    case CALL_SAVE_DELETE: call_save_delete(ctx); break;
    case CALL_SAVE_SIZE: call_save_size(ctx); break;
    case CALL_SAVE_FILE_READ: call_save_file_read(ctx); break;
    case CALL_SAVE_FILE_WRITE: call_save_file_write(ctx); break;
    case CALL_SAVE_FILE_CLOSE: call_save_file_close(ctx); break;
    case CALL_AUDIO_CREATE_STREAM: call_audio_create_stream(ctx); break;
    case CALL_AUDIO_INFO: call_audio_info(ctx); break;
    case CALL_AUDIO_STREAM_SET_FORMAT: call_audio_stream_set_format(ctx); break;
    case CALL_AUDIO_STREAM_START: call_audio_stream_start(ctx); break;
    case CALL_AUDIO_STREAM_PLAY: call_audio_stream_play(ctx); break;
    case CALL_AUDIO_STREAM_STOP: call_audio_stream_stop(ctx); break;
    case CALL_AUDIO_STREAM_PAUSE: call_audio_stream_pause(ctx); break;
    case CALL_AUDIO_BUF_LOCK: call_audio_buf_lock(ctx); break;
    case CALL_AUDIO_BUF_UNLOCK: call_audio_buf_unlock(ctx); break;
    case CALL_RENDERER_CREATE: call_renderer_create(ctx); break;
    case CALL_RENDERER_METHOD: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 1: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 2: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 3: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 4: call_renderer_method(ctx); break;
    case CALL_RENDERER_METHOD + 5: call_renderer_method6(ctx); break;
    case CALL_PLUGIN_SIZE: call_plugin_size(ctx); break;
    case CALL_PLUGIN_OPEN: call_plugin_open(ctx); break;
    case CALL_PLUGIN_LICENSE_STATE: call_plugin_license_state(ctx); break;
    case CALL_PLUGIN_FILE_READ: call_plugin_file_read(ctx); break;
    case CALL_PLUGIN_FILE_READ_STREAM: call_plugin_file_read_stream(ctx); break;
    case CALL_PLUGIN_FILE_STATUS: call_plugin_file_status(ctx); break;
    case CALL_PLUGIN_FILE_SEEK: call_plugin_file_seek(ctx); break;
    case CALL_PLUGIN_FILE_CLOSE: call_plugin_file_close(ctx); break;
    case CALL_PLUGIN_FILE_SIZE: ctx->r[0] = plugin_file_size(); break;
    case CALL_BACKBUFFER_GET_SIZE: call_backbuffer_get_size(ctx); break;
    case CALL_BACKBUFFER_GET_FORMAT: call_backbuffer_get_format(ctx); break;
    case CALL_BACKBUFFER_GET_PIXELS: call_backbuffer_get_pixels(ctx); break;
    case CALL_GAME_SERVICE_DONE: call_game_service_done(ctx); break;
    case CALL_ACHIEVEMENT_SET_OBSERVER: call_achievement_set_observer(ctx); break;
    case CALL_ACHIEVEMENT_REPORT: call_achievement_report(ctx); break;
    default: call_noop(ctx); break;
    }
}

static void hle_callback(Context *ctx) {
    NgaHleTrace *he = &nga_hle_ring[nga_hle_ring_idx++ & 31u];
    he->call_id = hle_current;
    he->lr = ctx->r[14];
    he->r0 = ctx->r[0];
    he->r1 = ctx->r[1];
    he->r2 = ctx->r[2];
    if (getenv("HLE_TRACE")) fprintf(stderr, "hle %d pc=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X\n", hle_current, ctx->r[14] - 4, ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3]);
    if (getenv("HLE_CALLBACK_TRACE")) fprintf(stderr, "cb enter %d pc=0x%08X lr=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X\n", hle_current, ctx->r[15], ctx->r[14], ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3]);
    hle_invoke(hle_current, ctx);
    if (getenv("HLE_CALLBACK_TRACE")) fprintf(stderr, "cb leave %d r0=0x%08X\n", hle_current, ctx->r[0]);
    import_return(ctx);
}

static uint32_t hle_alloc(Harness *harness, uint32_t size) {
    if (!size) return 0;
    if (size == 0x25800u) size = NGA_MAX_FB_PIX * 2u;
    else if (size == 0x4B000u) size = NGA_MAX_FB_PIX * 4u;
    /* Symbian RHeap-compatible cell header: the loader's buffer manager
       reads [ptr-4] as the allocation size (resource name strings have no
       game-written header, so without this it reads adjacent heap text as
       a gigabyte size and the compaction check throws). Layout: 8-byte
       header ([base+0]=0, [base+4]=rounded size), return base+8 (stays
       8-aligned; [ret-4] is the size, [ret-8] is zero). */
    if (size > HEAP_SIZE - 8u) fail("invalid allocation size", size);
    uint32_t usable = (size + 7u) & ~7u;
    uint32_t total = usable + 8u;
    if (total > HEAP_SIZE || harness->heap_next > HEAP_SIZE - total) fail("guest heap exhausted", size);
    uint32_t address = HEAP_BASE + harness->heap_next;
    harness->heap_next += total;
    guest_write32(address + 4, usable);
    uint32_t out = address + 8u;
    static int alloc_tr = -1;
    if (alloc_tr < 0) alloc_tr = getenv("HLE_ALLOC_TRACE") != NULL;
    if (alloc_tr) fprintf(stderr, "alloc 0x%08X size 0x%X lr=0x%08X\n", out, size, active_context ? active_context->r[14] : 0);
    return out;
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
        uint32_t spec_start = i - 1;
        int zero = 0, width = 0;
        if (c == '0') { zero = 1; c = (char)host_read8(ctx, fmt + ++i); }
        while (c >= '0' && c <= '9') {
            width = width * 10 + (c - '0');
            c = (char)host_read8(ctx, fmt + ++i);
        }
        if (c == '.') { do { c = (char)host_read8(ctx, fmt + ++i); } while ((c >= '0' && c <= '9') || c == '*'); }
        while (c == 'l' || c == 'h' || c == 'z') c = (char)host_read8(ctx, fmt + ++i);
        if (c == 'f' || c == 'F' || c == 'e' || c == 'E' || c == 'g' || c == 'G') {
            /* Double in the next (even-aligned) arg pair; hand the whole
               specifier to the host printf so width/precision/zero all
               behave. Fixes literal "%g" in formatted messages. */
            if (consumed & 1) consumed++;
            uint32_t lo = args[consumed < 8 ? consumed : 7];
            uint32_t hi = args[consumed + 1 < 8 ? consumed + 1 : 7];
            if (consumed < 8) consumed += 2;
            union { double d; uint64_t u; } dd; dd.u = ((uint64_t)hi << 32) | lo;
            char spec[32]; uint32_t sl = i - spec_start + 1;
            if (sl > 31) sl = 31;
            for (uint32_t k = 0; k < sl; k++) spec[k] = (char)host_read8(ctx, fmt + spec_start + k);
            spec[sl] = 0;
            char ob[128];
            snprintf(ob, sizeof(ob), spec, dd.d);
            for (char *p = ob; *p; p++) host_write8(ctx, out++, (uint8_t)*p);
            continue;
        }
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
    if (getenv("HLE_SPRINTF_TRACE")) { char fb[121], rb[121]; int i; for (i = 0; i < 120; i++) { uint8_t c = host_read8(ctx, fmt + i); if (!c) break; fb[i] = (char)c; } fb[i] = 0; for (i = 0; i < 120 && dest + i < out; i++) rb[i] = (char)host_read8(ctx, dest + i); rb[i] = 0; fprintf(stderr, "sprintf fmt=\"%s\" -> \"%s\" lr=0x%08X args=%08X %08X stk=%08X %08X %08X %08X\n", fb, rb, ctx->r[14], ctx->r[2], ctx->r[3], guest_read32(ctx->r[13]), guest_read32(ctx->r[13]+4), guest_read32(ctx->r[13]+8), guest_read32(ctx->r[13]+12)); }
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
    static int libm_tr = -1;
    if (libm_tr < 0) libm_tr = getenv("HLE_LIBM_TRACE") != NULL;
    if (libm_tr) {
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
    if (!strcmp(import->dll, "runtime") && import->ordinal == 10) {
        /* Two shapes share this slot: hle_factory(id, out_ptr) when r1 is a
           guest pointer and r0 is a small ID, and __aeabi_f2iz(float r0). */
        if (ctx->r[0] < 0x10000000u && ctx->r[1] >= 0x10000000u && ctx->r[1] < 0x30000000u) {
            hle_factory(ctx);
        } else {
            union { float f; uint32_t u; } a;
            a.u = ctx->r[0];
            ctx->r[0] = (uint32_t)(int32_t)a.f;
        }
        return;
    }
    if (!strcmp(import->dll, "runtime") && import->ordinal == 11) {
        if (nga_realtime_clock()) {
            /* Lower Bounce3D.exe's built-in 33333 us (30 FPS) spin-wait floor
               at 0x00059EEC to a 500 us safety floor so dt >= 0.0005s while
               allowing 60/120/VSync/Uncapped FPS at normal 1x game speed. */
            if (!nga_floor_patched) {
                nga_floor_patched = 1;
                if (guest_read32(0x00059EECu) == 33333u) {
                    guest_write32(0x00059EECu, 500u);
                }
            }
            /* Avoid burning 100% CPU inside the guest's 0x00059D94 spin-wait. */
            if (ctx->r[14] == 0x00059D98u) {
                SDL_DelayNS(200000ull);
            }
            hle_time_us = nga_guest_time_us();
        } else {
            hle_time_us += 16667;
        }
        ctx->r[0] = (uint32_t)hle_time_us;
        ctx->r[1] = (uint32_t)(hle_time_us >> 32);
        return;
    }
    if (!strcmp(import->dll, "runtime") && import->ordinal == 9) { ctx->r[0] = 0; return; }
    if (!strcmp(import->dll, "runtime") && import->ordinal == 12) {
        /* __aeabi_fadd(float r0, float r1) -> float r0. */
        union { float f; uint32_t u; } a, b;
        a.u = ctx->r[0]; b.u = ctx->r[1];
        a.f = a.f + b.f;
        ctx->r[0] = a.u;
        return;
    }
    if (!strcmp(import->dll, "ngiutil")) {
        union { float f; uint32_t u; } a, b;
        a.u = ctx->r[0]; b.u = ctx->r[1];
        if (import->ordinal == 13) { a.f = (b.f != 0.0f) ? (a.f / b.f) : 0.0f; ctx->r[0] = a.u; return; }
        if (import->ordinal == 14) { a.f = a.f * b.f; ctx->r[0] = a.u; return; }
        if (import->ordinal == 17) { a.f = b.f - a.f; ctx->r[0] = a.u; return; }
    }
    if (!strcmp(import->dll, "ArenaEnv")) {
        union { float f; uint32_t u; } a, b;
        a.u = ctx->r[0]; b.u = ctx->r[1];
        if (import->ordinal == 1) {
            if (isnan(a.f) || isnan(b.f)) {
                ctx->n = 0; ctx->z = 0; ctx->c = 1; ctx->v = 1;
            } else {
                ctx->n = (a.f < b.f) ? 1 : 0;
                ctx->z = (a.f == b.f) ? 1 : 0;
                ctx->c = (a.f >= b.f) ? 1 : 0;
                ctx->v = 0;
            }
            return;
        }
        if (import->ordinal == 2) { a.f = a.f - b.f; ctx->r[0] = a.u; return; }
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 72) {
        union { float f; uint32_t u; } a;
        a.u = ctx->r[0];
        a.f = floorf(a.f);
        ctx->r[0] = a.u;
        return;
    }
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
        static int ft_inited = 0;
        static uint32_t ft_val = 1767225600u;
        if (!ft_inited) {
            ft_inited = 1;
            const char *fixed = getenv("NGA_FIXED_TIME");
            if (fixed) ft_val = (uint32_t)strtoul(fixed, NULL, 0);
        }
        uint32_t value = ft_val;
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
    static int tr_450 = -1, tr_986 = -1;
    if (tr_450 < 0) { tr_450 = getenv("HLE_450_TRACE") != NULL; tr_986 = getenv("HLE_986_TRACE") != NULL; }
    if (tr_450 && !strcmp(import->dll, "libstdcpp") && import->ordinal == 450) {
        fprintf(stderr, "ord450 value=%d (0x%08X) lr=0x%08X\n", (int32_t)ctx->r[0], ctx->r[0], ctx->r[14]);
    }
    if (tr_986 && !strcmp(import->dll, "libstdcpp") && import->ordinal == 986) {
        fprintf(stderr, "ord986 value=%u (0x%08X) lr=0x%08X\n", ctx->r[0], ctx->r[0], ctx->r[14]);
    }
    if (!strcmp(import->dll, "libstdcpp") && (import->ordinal == 450 || import->ordinal == 986)) {
        /* int/uint to double bits (manual port ngage_platform rounds
           these through bits((double)value)). The stub 0.0 collapsed
           every converted count/scale to zero. */
        union { double d; uint64_t u; } r;
        r.d = (import->ordinal == 450) ? (double)(int32_t)ctx->r[0] : (double)ctx->r[0];
        ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
        return;
    }
    if (!strcmp(import->dll, "libstdcpp") && import->ordinal == 988) {
        /* __aeabi_ui2f: uint32 in r0 to single-precision float in r0. */
        union { float f; uint32_t u; } out;
        out.f = (float)(uint32_t)ctx->r[0];
        ctx->r[0] = out.u;
        return;
    }
    if (!strcmp(import->dll, "libstdcpp") && import->ordinal == 990) {
        /* Allocator-shaped at every observed site (small r0 size, extra
           args, sometimes a completion callback); the u64-to-float reading
           breaks a 100KB buffer request (r6=100000.0f used as pointer).
           If a float-shaped site ever appears, split by shape. */
        ctx->r[0] = hle_alloc((Harness *)ctx->user, ctx->r[0]);
        return;
    }
    if (!strcmp(import->dll, "libstdcpp") && import->ordinal == 992) {
        /* Allocator family (all observed sites pass sizes/counts/ctors,
           never float pairs; callers null-check the result). A predicate
           reading of 992 was disproved by the call shapes. */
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
        if (ctx->r[14] >= 0x000BC2F0u && ctx->r[14] < 0x000BC440u) {
            if (!nga_n3d_ctx && ctx->r[4] >= 0x20000000u && ctx->r[4] < 0x30000000u) {
                nga_n3d_ctx = ctx->r[4];
                nga_n3d_arg1 = hle_backbuffer;
                nga_n3d_arg2 = 0x100000u;
            }
            if (ctx->r[0] < NGA_MAX_FB_PIX * 4u) {
                ctx->r[0] = hle_alloc((Harness *)ctx->user, NGA_MAX_FB_PIX * 4u);
                return;
            }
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
    if (!strcmp(import->dll, "libc") && import->ordinal == 378) {
        /* strtok(char *str, const char *delim) */
        static uint32_t strtok_pos;
        uint32_t p = ctx->r[0] ? ctx->r[0] : strtok_pos;
        uint32_t delim_p = ctx->r[1];
        if (!p || !delim_p) { ctx->r[0] = 0; return; }
        char delim[64];
        for (int i = 0; i < 63; i++) {
            delim[i] = (char)host_read8(ctx, delim_p + (uint32_t)i);
            if (!delim[i]) break;
        }
        delim[63] = 0;
        while (1) {
            uint8_t c = host_read8(ctx, p);
            if (!c) { strtok_pos = 0; ctx->r[0] = 0; return; }
            if (!strchr(delim, (char)c)) break;
            p++;
        }
        uint32_t tok = p;
        while (1) {
            uint8_t c = host_read8(ctx, p);
            if (!c) { strtok_pos = p; break; }
            if (strchr(delim, (char)c)) {
                host_write8(ctx, p, 0);
                strtok_pos = p + 1u;
                break;
            }
            p++;
        }
        ctx->r[0] = tok;
        return;
    }
    if (!strcmp(import->dll, "libc") && (import->ordinal == 380 || import->ordinal == 384)) {
        /* strtol (380) / strtoul (384)(const char *nptr, char **endptr, int base) */
        uint32_t s_addr = ctx->r[0], endp_addr = ctx->r[1];
        int base = (int)ctx->r[2];
        char buf[128];
        if (!s_addr) { ctx->r[0] = 0; return; }
        for (int i = 0; i < 127; i++) {
            buf[i] = (char)host_read8(ctx, s_addr + (uint32_t)i);
            if (!buf[i]) break;
        }
        buf[127] = 0;
        char *end = buf;
        uint32_t res = (import->ordinal == 380)
            ? (uint32_t)(int32_t)strtol(buf, &end, base)
            : (uint32_t)strtoul(buf, &end, base);
        if (endp_addr) guest_write32(endp_addr, s_addr + (uint32_t)(end - buf));
        ctx->r[0] = res;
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
    if (!strcmp(import->dll, "libc") && import->ordinal == 232) {
        /* memcmp(const void *s1, const void *s2, size_t n) */
        uint32_t a = ctx->r[0], b = ctx->r[1], n = ctx->r[2];
        int diff = 0;
        for (uint32_t i = 0; i < n; i++) {
            int ca = host_read8(ctx, a + i), cb = host_read8(ctx, b + i);
            if (ca != cb) { diff = ca - cb; break; }
        }
        ctx->r[0] = (uint32_t)diff;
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
        /* strchr-or-strcat by argument size (manual port thunk 0x15c): byte
           values (< 0x100) are strchr, pointers (>= 0x8000 in .text/.rodata
           or heap/stack) are strcat. Using 0x10000 previously misrouted
           low-.rodata literals like "_" at 0x0000C448 / 0x0000D69C! */
        uint32_t text = ctx->r[0], arg = ctx->r[1];
        if (arg < 0x100u) {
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
        /* crc32(uLong crc, const Bytef *buf, uInt len) */
        uint32_t crc = ctx->r[0], buf = ctx->r[1], len = ctx->r[2];
        if (!buf) { ctx->r[0] = 0; return; }
        crc = ~crc;
        for (uint32_t i = 0; i < len; i++) {
            crc ^= host_read8(ctx, buf + i);
            for (int b = 0; b < 8; b++)
                crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
        ctx->r[0] = ~crc;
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
        if (!getenv("NGA_NO_REAL_RENDERER") && !strcmp(name, "1")) {
            if (getenv("NGA_NR_TRACE"))
                fprintf(stderr, "BBVdl_ord4 name=1 -> REAL NRenderer export1 lr=0x%08X\n", ctx->r[14]);
            ctx->r[0] = 0x11007658u;
            return;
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
    if (import && (!strcmp(import->dll, "scppnwdl") || !strcmp(import->dll, "drtaeabi"))
        && (import->ordinal == 3 || import->ordinal == 5 || import->ordinal == 7
            || import->ordinal == 158 || import->ordinal == 184)) {
        /* TEMP scppnwdl/drtaeabi bring-up: log call shape. */
        fprintf(stderr, "nrdep %s_ord%u r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X lr=0x%08X\n",
            import->dll, import->ordinal, ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3], ctx->r[14]);
        if (!strcmp(import->dll, "scppnwdl") && (import->ordinal == 5 || import->ordinal == 7)) {
            uint32_t size = ctx->r[0] ? ctx->r[0] : 0x400u;
            ctx->r[0] = hle_alloc((Harness *)ctx->user, size);
            return;
        }
        if (!strcmp(import->dll, "scppnwdl") && import->ordinal == 7) {
            /* ord7(size): allocate the renderer instance (export1 checks
               for NULL and inits it via FUN_0000f58c). Heap pages are
               calloc-zeroed. */
            uint32_t size = ctx->r[0] ? ctx->r[0] : 0xB4u;
            ctx->r[0] = hle_alloc((Harness *)ctx->user, size);
            return;
        }
        ctx->r[0] = 0;
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 167) {
        uint32_t dst = ctx->r[0], src = ctx->r[1], count = ctx->r[2];
        for (uint32_t i = 0; i < count; i++) host_write8(ctx, dst + i, host_read8(ctx, src + i));
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 135) {
        /* __aeabi_idivmod: int32(r0) / int32(r1) -> q(r0), r(r1). */
        int32_t num = (int32_t)ctx->r[0], den = (int32_t)ctx->r[1];
        int32_t q = 0, r = 0;
        if (den != 0) {
            if (num == INT32_MIN && den == -1) { q = INT32_MIN; r = 0; }
            else { q = num / den; r = num % den; }
        }
        ctx->r[0] = (uint32_t)q;
        ctx->r[1] = (uint32_t)r;
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 155) {
        /* __aeabi_uidivmod: uint32(r0) / uint32(r1) -> q(r0), r(r1). */
        uint32_t numerator = ctx->r[0], denominator = ctx->r[1];
        ctx->r[0] = denominator ? numerator / denominator : 0;
        ctx->r[1] = denominator ? numerator % denominator : 0;
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 139) {
        /* __aeabi_ldivmod: int64(r0,r1) / int64(r2,r3) -> q(r0,r1), r(r2,r3).
           Used by NRenderer frustum plane normalizer (0xBDF70) and 3D polygon
           clipper (0xA1580) with signed fixed-point operands. */
        int64_t num = (int64_t)(((uint64_t)ctx->r[1] << 32) | ctx->r[0]);
        int64_t den = (int64_t)(((uint64_t)ctx->r[3] << 32) | ctx->r[2]);
        int64_t q = 0, r = 0;
        if (den != 0) {
            if (num == INT64_MIN && den == -1) { q = INT64_MIN; r = 0; }
            else { q = num / den; r = num % den; }
        }
        ctx->r[0] = (uint32_t)(uint64_t)q; ctx->r[1] = (uint32_t)((uint64_t)q >> 32);
        ctx->r[2] = (uint32_t)(uint64_t)r; ctx->r[3] = (uint32_t)((uint64_t)r >> 32);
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
        if (import->ordinal == 148) {
            /* tanf(float r0) -> float r0 (used in 3D projection 0x7A3E0). */
            union { float f; uint32_t u; } a;
            a.u = ctx->r[0];
            a.f = tanf(a.f);
            ctx->r[0] = a.u;
            return;
        }
        if (import->ordinal == 33) {
            /* atanf(float r0) -> float r0 (used in camera FOV 0x98CA0/0x98DD8). */
            union { float f; uint32_t u; } a;
            a.u = ctx->r[0];
            a.f = atanf(a.f);
            ctx->r[0] = a.u;
            return;
        }
        if (import->ordinal == 23) {
            union { float f; uint32_t u; } a;
            a.u = ctx->r[0]; a.f = acosf(a.f); ctx->r[0] = a.u; return;
        }
        if (import->ordinal == 31) {
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            r.d = atan2(x.d, y.d);
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
            return;
        }
        if (import->ordinal == 32) {
            union { float f; uint32_t u; } a, b, out;
            a.u = ctx->r[0]; b.u = ctx->r[1];
            out.f = atan2f(a.f, b.f);
            ctx->r[0] = out.u;
            return;
        }
        if (import->ordinal == 44) {
            union { float f; uint32_t u; } a;
            a.u = ctx->r[0]; a.f = cosf(a.f); ctx->r[0] = a.u; return;
        }
        if (import->ordinal == 59) {
            union { float f; uint32_t u; } a;
            a.u = ctx->r[0]; a.f = fabsf(a.f); ctx->r[0] = a.u; return;
        }
        if (import->ordinal == 75) {
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            r.d = y.d != 0.0 ? fmod(x.d, y.d) : 0.0;
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
            return;
        }
        if (import->ordinal == 76) {
            union { float f; uint32_t u; } a, b;
            a.u = ctx->r[0]; b.u = ctx->r[1];
            a.f = b.f != 0.0f ? fmodf(a.f, b.f) : 0.0f;
            ctx->r[0] = a.u; return;
        }
        if (import->ordinal == 141) {
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            r.d = sin(x.d);
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32); return;
        }
        if (import->ordinal == 142) {
            union { float f; uint32_t u; } a;
            a.u = ctx->r[0]; a.f = sinf(a.f); ctx->r[0] = a.u; return;
        }
        if (import->ordinal == 145) {
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            r.d = x.d >= 0.0 ? sqrt(x.d) : 0.0;
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32); return;
        }
        if (import->ordinal == 146) {
            union { float f; uint32_t u; } a;
            a.u = ctx->r[0]; a.f = sqrtf(a.f); ctx->r[0] = a.u; return;
        }
        if (import->ordinal != 122 && import->ordinal != 67) {
            static uint8_t seen_libm[256];
            if (import->ordinal < 256 && !seen_libm[import->ordinal]) {
                seen_libm[import->ordinal] = 1;
                fprintf(stderr, "UNHANDLED libm_ord%u r0=0x%08X r1=0x%08X lr=0x%08X\n",
                    import->ordinal, ctx->r[0], ctx->r[1], ctx->r[14]);
            }
        }
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 248) {
        /* nanosleep(timespec*, NULL): the loading scene (lr=0x0003C504)
           spin-sleeps here waiting for the 1-byte flag scene+0x61 to clear.
           Single-threaded, the main thread cannot tick concurrently, so pump
           the loading scene's vfunc4 (0x3B034) directly ONLY for that caller
           and ONLY while the 1-byte flag is non-zero. Other callers (such as
           f_0004F160 at lr=0x0004F244 or f_0004F0C4 at lr=0x0004F0F4) must
           never pump a stale/destroyed loading scene. */
        ctx->r[0] = 0;
        if (ctx->r[14] == 0x0003C504u && hle_load_scene && hle_pump_total < 50000) {
            uint8_t flag = host_read8(ctx, hle_load_scene + 0x61u);
            for (int i = 0; i < 3 && flag && hle_pump_total < 50000; i++) {
                hle_call_guest(ctx, 0x3B034u, hle_load_scene);
                hle_pump_total++;
                flag = host_read8(ctx, hle_load_scene + 0x61u);
            }
            if (getenv("HLE_PUMP_TRACE")) fprintf(stderr, "pump total=%u scene_state=%d flag61=%u lr=0x%08X\n",
                hle_pump_total, (int)guest_read32(hle_load_scene + 0x3Cu), (unsigned)flag, ctx->r[14]);
            if (!flag) {
                hle_load_scene = 0;
            } else if (nga_realtime_clock()) {
                /* Yield briefly in realtime windowed mode so wall-clock fade timers
                   advance without burning 100% CPU or exhausting hle_pump_total. */
                SDL_Delay(1);
            }
        } else if (nga_realtime_clock()) {
            /* Avoid 100% CPU busy-spin if anything else spin-sleeps in nanosleep. */
            SDL_Delay(1);
        }
        return;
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
        case 4:
        case 5: {
            /* Single-precision float compare (r0 vs r1), setting ARM NZCV:
               == -> 0110, < -> 1000, > -> 0010, unordered -> 0011. */
            a.u = ctx->r[0]; b.u = ctx->r[1];
            if (isnan(a.f) || isnan(b.f)) {
                ctx->n = 0; ctx->z = 0; ctx->c = 1; ctx->v = 1;
            } else {
                ctx->n = (a.f < b.f) ? 1 : 0;
                ctx->z = (a.f == b.f) ? 1 : 0;
                ctx->c = (a.f >= b.f) ? 1 : 0;
                ctx->v = 0;
            }
            return;
        }
        case 6: {
            /* Single-precision float compare, reversed operands (r1 vs r0). */
            a.u = ctx->r[1]; b.u = ctx->r[0];
            if (isnan(a.f) || isnan(b.f)) {
                ctx->n = 0; ctx->z = 0; ctx->c = 1; ctx->v = 1;
            } else {
                ctx->n = (a.f < b.f) ? 1 : 0;
                ctx->z = (a.f == b.f) ? 1 : 0;
                ctx->c = (a.f >= b.f) ? 1 : 0;
                ctx->v = 0;
            }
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
        case 7: {
            /* __aeabi_d2f: single double in r0/r1 to float in r0. */
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            a.f = (float)x.d;
            ctx->r[0] = a.u;
            return;
        }
        case 27: {
            /* __aeabi_f2uiz: single float in r0 to uint32 in r0 (used by
               mesh collision 0x20378/0x214E8 before isqrt FUN_0001FF08). */
            a.u = ctx->r[0];
            ctx->r[0] = (a.f >= 0.0f) ? (uint32_t)a.f : 0u;
            return;
        }
        case 24: {
            /* __aeabi_f2d: single float in r0 to double in r0/r1. */
            a.u = ctx->r[0];
            r.d = (double)a.f;
            ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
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
        case 2: {
            /* Double-precision float compare (r0:r1 vs r2:r3), ARM NZCV. */
            x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            if (isnan(x.d) || isnan(y.d)) {
                ctx->n = 0; ctx->z = 0; ctx->c = 1; ctx->v = 1;
            } else {
                ctx->n = (x.d < y.d) ? 1 : 0;
                ctx->z = (x.d == y.d) ? 1 : 0;
                ctx->c = (x.d >= y.d) ? 1 : 0;
                ctx->v = 0;
            }
            return;
        }
        case 3: {
            /* Double-precision float compare, reversed operands (r2:r3 vs r0:r1). */
            x.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
            y.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
            if (isnan(x.d) || isnan(y.d)) {
                ctx->n = 0; ctx->z = 0; ctx->c = 1; ctx->v = 1;
            } else {
                ctx->n = (x.d < y.d) ? 1 : 0;
                ctx->z = (x.d == y.d) ? 1 : 0;
                ctx->c = (x.d >= y.d) ? 1 : 0;
                ctx->v = 0;
            }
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
            if (getenv("NGA_BG_DEBUG") && ctx->r[14] == 0x0003DB3Cu) {
                static int spr_dbg_left2 = 300;
                uint32_t app2 = guest_read32(0x00400058u);
                uint32_t gfm2 = (app2 >= HEAP_BASE && app2 < HEAP_BASE + HEAP_SIZE) ? guest_read32(app2 + 0x270u) : 0u;
                uint32_t nsc2 = (gfm2 >= HEAP_BASE && gfm2 < HEAP_BASE + HEAP_SIZE) ? guest_read32(gfm2 + 0x128u) : 0u;
                uint32_t sarr2 = (gfm2 >= HEAP_BASE && gfm2 < HEAP_BASE + HEAP_SIZE) ? guest_read32(gfm2 + 0x124u) : 0u;
                uint32_t top2 = (nsc2 && sarr2 >= HEAP_BASE && sarr2 < HEAP_BASE + HEAP_SIZE) ? guest_read32(sarr2 + (nsc2 - 1u) * 4u) : 0u;
                uint32_t vt2 = (top2 >= HEAP_BASE && top2 < HEAP_BASE + HEAP_SIZE) ? guest_read32(top2) : 0u;
                if (spr_dbg_left2 > 0 && (vt2 == 0x000F0844u || vt2 == 0x000F0460u)) {
                    uint32_t sp = ctx->r[13];
                    int32_t cx0 = (int32_t)guest_read32(sp + 0x4Cu), cy0 = (int32_t)guest_read32(sp + 0x48u);
                    int32_t cx1 = (int32_t)guest_read32(sp + 0x44u), cy1 = (int32_t)guest_read32(sp + 0x40u);
                    int32_t dx0 = (int32_t)guest_read32(sp + 0x60u), dy0 = (int32_t)guest_read32(sp + 0x64u);
                    int32_t dx1 = (int32_t)guest_read32(sp + 0x68u), dy1 = (int32_t)guest_read32(sp + 0x6Cu);
                    spr_dbg_left2--;
                    fprintf(stderr, "BGSPR2 vt=%08X ready=%d clip=(%d,%d)-(%d,%d) dst=(%d,%d)-(%d,%d) fb=%ux%u ndcw=%.2f ndch=%.2f\n",
                            vt2, gles_ready, cx0, cy0, cx1, cy1, dx0, dy0, dx1, dy1, nga_fb_w, nga_fb_h,
                            nga_fb_w ? 2.0f * (float)(cx1 - cx0) / (float)nga_fb_w : 0.0f,
                            nga_fb_h ? 2.0f * (float)(cy1 - cy0) / (float)nga_fb_h : 0.0f);
                    fflush(stderr);
                }
            }
            if (gles_ready && gles_enabled && ctx->r[14] == 0x0003DB3Cu) {
                gles_submit_2d_sprite(ctx, hle_framebuffer, nga_fb_w, nga_fb_h);
            }
            if (ctx->r[14] == 0x0007B504u) {
                uint32_t clr = guest_read32(ctx->r[13] + 12u);
                uint32_t src_flt = ctx->r[4];
                uint32_t dst_fix = ctx->r[5];
                if (src_flt >= 0x10000000u && src_flt < 0x30000000u &&
                    dst_fix >= 0x10000000u && dst_fix < 0x30000000u) {
                    if (clr == 0x0007B524u) {
                        /* SetCameraMatrix: capture exact float vs fixed-point ViewMatrix error. */
                        float mf[12];
                        int32_t mi[12];
                        for (int i = 0; i < 12; i++) mf[i] = nga_read_f32(src_flt + (uint32_t)i * 4u);
                        for (int i = 0; i < 11; i++) mi[i] = (int32_t)guest_read32(dst_fix + (uint32_t)i * 4u);
                        mi[11] = (int32_t)mf[11];
                        gles_cam_R_flt[0] = mf[0]; gles_cam_R_flt[1] = mf[1]; gles_cam_R_flt[2] = mf[2];
                        gles_cam_R_flt[3] = mf[4]; gles_cam_R_flt[4] = mf[5]; gles_cam_R_flt[5] = mf[6];
                        gles_cam_R_flt[6] = mf[8]; gles_cam_R_flt[7] = mf[9]; gles_cam_R_flt[8] = mf[10];
                        gles_cam_T_flt[0] = mf[3]; gles_cam_T_flt[1] = mf[7]; gles_cam_T_flt[2] = mf[11];
                        gles_cam_R_fix[0] = mi[0]; gles_cam_R_fix[1] = mi[1]; gles_cam_R_fix[2] = mi[2];
                        gles_cam_R_fix[3] = mi[4]; gles_cam_R_fix[4] = mi[5]; gles_cam_R_fix[5] = mi[6];
                        gles_cam_R_fix[6] = mi[8]; gles_cam_R_fix[7] = mi[9]; gles_cam_R_fix[8] = mi[10];
                        gles_cam_T_fix[0] = mi[3]; gles_cam_T_fix[1] = mi[7]; gles_cam_T_fix[2] = mi[11];
                        /* P_cam = -R_flt^T * T_flt; view-space error at P_cam = -(R_fix * P_cam + T_fix).
                           Cancels both integer T_view truncation AND 16.16 R_view * |P_cam| jitter. */
                        double px = -((double)mf[0]*mf[3] + (double)mf[4]*mf[7] + (double)mf[8]*mf[11]);
                        double py = -((double)mf[1]*mf[3] + (double)mf[5]*mf[7] + (double)mf[9]*mf[11]);
                        double pz = -((double)mf[2]*mf[3] + (double)mf[6]*mf[7] + (double)mf[10]*mf[11]);
                        const double inv16 = 1.0 / 65536.0;
                        float ex = (float)-(((double)mi[0]*inv16*px + (double)mi[1]*inv16*py + (double)mi[2]*inv16*pz) + (double)mi[3]);
                        float ey = (float)-(((double)mi[4]*inv16*px + (double)mi[5]*inv16*py + (double)mi[6]*inv16*pz) + (double)mi[7]);
                        float ez = (float)-(((double)mi[8]*inv16*px + (double)mi[9]*inv16*py + (double)mi[10]*inv16*pz) + (double)mi[11]);
                        if (fabsf(ex) < 4.0f && fabsf(ey) < 4.0f && fabsf(ez) < 4.0f) {
                            gles_cam_err[0] = ex; gles_cam_err[1] = ey; gles_cam_err[2] = ez;
                        } else {
                            gles_cam_err[0] = mf[3] - (float)mi[3];
                            gles_cam_err[1] = mf[7] - (float)mi[7];
                            gles_cam_err[2] = mf[11] - (float)mi[11];
                        }
                        gles_obj_err[0] = gles_cam_err[0];
                        gles_obj_err[1] = gles_cam_err[1];
                        gles_obj_err[2] = gles_cam_err[2];
                        gles_cam_err_valid = 1;
                    } else if (clr == 0x0007C7C8u && gles_cam_err_valid) {
                        /* SetWorldMatrix: exact WV translation error at object origin. */
                        float wx = nga_read_f32(src_flt + 12u);
                        float wy = nga_read_f32(src_flt + 28u);
                        float wz = nga_read_f32(src_flt + 44u);
                        int32_t wix = (int32_t)guest_read32(dst_fix + 12u);
                        int32_t wiy = (int32_t)guest_read32(dst_fix + 28u);
                        int32_t wiz = (int32_t)wz;
                        if (wix == 0 && wiy == 0 && wiz == 0 && wx == 0.0f && wy == 0.0f && wz == 0.0f) {
                            gles_obj_err[0] = gles_cam_err[0];
                            gles_obj_err[1] = gles_cam_err[1];
                            gles_obj_err[2] = gles_cam_err[2];
                        } else {
                            double tx_ex = (double)gles_cam_R_flt[0]*wx + (double)gles_cam_R_flt[1]*wy + (double)gles_cam_R_flt[2]*wz + (double)gles_cam_T_flt[0];
                            double ty_ex = (double)gles_cam_R_flt[3]*wx + (double)gles_cam_R_flt[4]*wy + (double)gles_cam_R_flt[5]*wz + (double)gles_cam_T_flt[1];
                            double tz_ex = (double)gles_cam_R_flt[6]*wx + (double)gles_cam_R_flt[7]*wy + (double)gles_cam_R_flt[8]*wz + (double)gles_cam_T_flt[2];
                            int32_t tx_fx = nr_mul16_round(gles_cam_R_fix[0], wix) + nr_mul16_round(gles_cam_R_fix[1], wiy) + nr_mul16_round(gles_cam_R_fix[2], wiz) + gles_cam_T_fix[0];
                            int32_t ty_fx = nr_mul16_round(gles_cam_R_fix[3], wix) + nr_mul16_round(gles_cam_R_fix[4], wiy) + nr_mul16_round(gles_cam_R_fix[5], wiz) + gles_cam_T_fix[1];
                            int32_t tz_fx = nr_mul16_round(gles_cam_R_fix[6], wix) + nr_mul16_round(gles_cam_R_fix[7], wiy) + nr_mul16_round(gles_cam_R_fix[8], wiz) + gles_cam_T_fix[2];
                            float ex = (float)(tx_ex - (double)tx_fx);
                            float ey = (float)(ty_ex - (double)ty_fx);
                            float ez = (float)(tz_ex - (double)tz_fx);
                            gles_obj_err[0] = (fabsf(ex) < 4.0f) ? ex : gles_cam_err[0];
                            gles_obj_err[1] = (fabsf(ey) < 4.0f) ? ey : gles_cam_err[1];
                            gles_obj_err[2] = (fabsf(ez) < 4.0f) ? ez : gles_cam_err[2];
                        }
                    }
                }
            }
            a.u = ctx->r[0]; ctx->r[0] = (uint32_t)(int32_t)a.f; return;
        case 37:
            a.u = ctx->r[0]; b.u = ctx->r[1]; a.f = a.f * b.f; ctx->r[0] = a.u; return;
        case 36:
            a.u = ctx->r[0]; b.u = ctx->r[1]; a.f = b.f != 0.0f ? a.f / b.f : 0.0f; ctx->r[0] = a.u; return;
        case 42:
            a.f = (float)(int32_t)ctx->r[0]; ctx->r[0] = a.u; return;
        case 48: {
            int64_t v = (int64_t)(((uint64_t)ctx->r[1] << 32) | ctx->r[0]);
            a.f = (float)v; ctx->r[0] = a.u; return;
        }
        case 29:
            a.u = ctx->r[0]; b.u = ctx->r[1]; a.f = a.f + b.f; ctx->r[0] = a.u; return;
        case 39:
            a.u = ctx->r[0]; b.u = ctx->r[1]; a.f = b.f - a.f; ctx->r[0] = a.u; return;
        case 40:
            a.u = ctx->r[0]; b.u = ctx->r[1]; a.f = a.f - b.f; ctx->r[0] = a.u; return;
        case 46:
            a.f = (float)(int32_t)ctx->r[0]; ctx->r[0] = a.u; return;
        default:
            if (getenv("NGA_UNHANDLED_TRACE")) {
                static uint8_t seen_dfp[64];
                if (import->ordinal < 64 && !seen_dfp[import->ordinal]) {
                    seen_dfp[import->ordinal] = 1;
                    fprintf(stderr, "UNHANDLED dfpaeabi_ord%u r0=0x%08X r1=0x%08X lr=0x%08X\n",
                        import->ordinal, ctx->r[0], ctx->r[1], ctx->r[14]);
                }
            }
            ctx->r[0] = 0; return;
        }
    }
    if (!strcmp(import->dll, "libm") && import->ordinal == 67) {
        union { float f; uint32_t u; } a;
        a.u = ctx->r[0]; a.f = floorf(a.f); ctx->r[0] = a.u; return;
    }
    if (!strcmp(import->dll, "libc") && import->ordinal == 270) {
        ctx->r[0] = (uint32_t)(rand() & 0x7fffffff);
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 143) {
        /* __aeabi_memclr(dest, n): zero-fill n bytes at dest (e.g. audio PCM clear at 0x9A54). */
        uint32_t dst = ctx->r[0], count = ctx->r[1];
        while (count > 0) {
            uint32_t doff = dst & (PAGE_SIZE - 1u);
            uint32_t chunk = PAGE_SIZE - doff;
            if (chunk > count) chunk = count;
            memset(page_for(dst, 1) + doff, 0, chunk);
            dst += chunk; count -= chunk;
        }
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 198) {
        uint32_t ptr = ctx->r[0], count = ctx->r[1], size = ctx->r[2], dtor = ctx->r[3];
        if (size && dtor >= 0x8000u && dtor < 0x100000u) {
            for (uint32_t i = count; i-- > 0;) hle_call_guest(ctx, dtor, ptr + i * size);
        }
        ctx->r[0] = ptr;
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 144) {
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && (import->ordinal == 146 || import->ordinal == 147)) {
        uint32_t dst = ctx->r[0], src = ctx->r[1], count = ctx->r[2];
        while (count > 0) {
            uint32_t doff = dst & (PAGE_SIZE - 1u), soff = src & (PAGE_SIZE - 1u);
            uint32_t chunk = PAGE_SIZE - (doff > soff ? doff : soff);
            if (chunk > count) chunk = count;
            memmove(page_for(dst, 1) + doff, page_for(src, 0) + soff, chunk);
            dst += chunk; src += chunk; count -= chunk;
        }
        return;
    }
    {
        static int tr_152 = -1;
        if (tr_152 < 0) tr_152 = getenv("HLE_152_TRACE") != NULL;
        if (tr_152 && import && !strcmp(import->dll, "drtaeabi") && (import->ordinal == 149 || import->ordinal == 152)) {
            fprintf(stderr, "dr152 ord=%u r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X lr=0x%08X\n", import->ordinal, ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3], ctx->r[14]);
        }
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 149) {
        /* memcpy/memmove shape (dst, src, n): the 64A24 buffer compaction
           copies live entries through here; the no-op default left
           stale data in the compacted buffer. */
        uint32_t dst = ctx->r[0], src = ctx->r[1], count = ctx->r[2];
        if (src < dst && src + count > dst) {
            for (uint32_t i = count; i-- > 0;) host_write8(ctx, dst + i, host_read8(ctx, src + i));
        } else {
            while (count > 0) {
                uint32_t doff = dst & (PAGE_SIZE - 1u), soff = src & (PAGE_SIZE - 1u);
                uint32_t chunk = PAGE_SIZE - (doff > soff ? doff : soff);
                if (chunk > count) chunk = count;
                memmove(page_for(dst, 1) + doff, page_for(src, 0) + soff, chunk);
                dst += chunk; src += chunk; count -= chunk;
            }
        }
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 152) {
        /* fill shape (dst, size, value): fresh allocations are filled
           (e.g. 0xFF) right after alloc; all observed calls pass 0xFF.
           Treating it as memcpy faulted on the size operand. */
        uint32_t dst = ctx->r[0], count = ctx->r[1];
        uint8_t value = (uint8_t)ctx->r[2];
        /* When GLES2 handles 3D, skip redundant CPU Z-buffer clear at 0x0007B174. */
        if (gles_ready && gles_enabled && ctx->r[14] == 0x0007B174u) return;
        while (count > 0) {
            uint32_t doff = dst & (PAGE_SIZE - 1u);
            uint32_t chunk = PAGE_SIZE - doff;
            if (chunk > count) chunk = count;
            memset(page_for(dst, 1) + doff, value, chunk);
            dst += chunk; count -= chunk;
        }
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
        /* __aeabi_ldivmod: int64(r0,r1) / int64(r2,r3) -> q(r0,r1), r(r2,r3). */
        int64_t num = (int64_t)(((uint64_t)ctx->r[1] << 32) | ctx->r[0]);
        int64_t den = (int64_t)(((uint64_t)ctx->r[3] << 32) | ctx->r[2]);
        int64_t q = den ? (num / den) : 0;
        int64_t r = den ? (num % den) : 0;
        ctx->r[0] = (uint32_t)(uint64_t)q;
        ctx->r[1] = (uint32_t)((uint64_t)q >> 32);
        ctx->r[2] = (uint32_t)(uint64_t)r;
        ctx->r[3] = (uint32_t)((uint64_t)r >> 32);
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 192) {
        /* Array copy (dst, src, count, size): the single observed call
           copies formatted message-arg structs (plain words + inline
           chars, memcpy-safe). The stub left dst uninitialized and the
           formatter built the exception text from garbage. */
        uint32_t dest = ctx->r[0], src = ctx->r[1], count = ctx->r[2], size = ctx->r[3];
        for (uint32_t i = 0; i < count; i++)
            for (uint32_t j = 0; j < size; j++)
                host_write8(ctx, dest + i * size + j, host_read8(ctx, src + i * size + j));
        ctx->r[0] = dest;
        return;
    }
    if (!strcmp(import->dll, "drtaeabi") && import->ordinal == 194) {
        uint32_t dest = ctx->r[0], count = ctx->r[1], size = ctx->r[2], ctor = ctx->r[3];
        if (size) for (uint32_t i = 0; i < count; i++) hle_call_guest(ctx, ctor, dest + i * size);
        ctx->r[0] = dest;
        return;
    }
    if (getenv("NGA_UNHANDLED_TRACE")) {
        static struct { const char *dll; uint32_t ord; } seen_u[64];
        static int nu;
        int f = 0;
        for (int i = 0; i < nu; i++) if (seen_u[i].ord == import->ordinal && !strcmp(seen_u[i].dll, import->dll)) { f = 1; break; }
        if (!f && nu < 64) {
            seen_u[nu].dll = import->dll; seen_u[nu].ord = import->ordinal; nu++;
            fprintf(stderr, "UNHANDLED %s_ord%u r0=0x%08X r1=0x%08X lr=0x%08X\n",
                import->dll, import->ordinal, ctx->r[0], ctx->r[1], ctx->r[14]);
        }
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
    static int hle_tr = -1;
    if (hle_tr < 0) hle_tr = getenv("HLE_TRACE") != NULL;
    uint32_t lr = ctx->r[14];
    uint32_t index = ctx->r[3];
    uint32_t count = host_read8(ctx, lr - 1);
    uint32_t offset = host_read8(ctx, lr + (index < count ? index : count));
    uint32_t target = lr + (offset << 1);
    if (UNLIKELY(hle_tr)) fprintf(stderr, "switch8 lr=0x%08X index=%u count=%u offset=0x%02X target=0x%08X\n", lr, index, count, offset, target);
    ctx->r[15] = target & ~1u;
    ctx->thumb = (uint8_t)(target & 1u);
}

static int nga_dirty;
/* TEMP diagnosis for flicker (remove before P4 done): per-slot histogram. */
static void import_stub(Context *ctx) {
    static int throw_tr = -1, loopimp_tr = -1;
    if (UNLIKELY(throw_tr < 0)) {
        throw_tr = getenv("HLE_THROW_TRACE") != NULL;
        loopimp_tr = getenv("HLE_LOOPIMP_TRACE") != NULL;
    }
    Harness *harness = (Harness *)ctx->user;
    int index = harness->current_import;
    ImportInfo *import = NULL;
    if (index >= 0 && (size_t)index < harness->import_count) {
        import = &harness->imports[index];
        NgaImpTrace *ie = &nga_imp_ring[nga_imp_ring_idx++ & 31u];
        ie->dll = import->dll;
        ie->ord = import->ordinal;
        ie->lr = ctx->r[14];
        ie->r0 = ctx->r[0];
        ie->r1 = ctx->r[1];
        if (UNLIKELY(harness->trace_imports)) {
            fprintf(stderr, "import %s_ord%u from 0x%08X (r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X)\n",
                    import->dll, import->ordinal, ctx->r[14], ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3]);
        }
    }
    if (UNLIKELY(throw_tr) && import && !strcmp(import->dll, "drtaeabi") && import->ordinal == 191) {
        fprintf(stderr, "throw191 lr=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X\n", ctx->r[14], ctx->r[0], ctx->r[1], ctx->r[2]);
        fprintf(stderr, "throw191 heap_next=0x%08X heap_size=0x%08X\n", ((Harness *)ctx->user)->heap_next, HEAP_SIZE);
    }
    if (UNLIKELY(loopimp_tr) && harness->current_import >= 0 && (uint32_t)ctx->r[14] >= 0x2614Cu && (uint32_t)ctx->r[14] < 0x28000u) {
        ImportInfo *ii = &harness->imports[harness->current_import];
        static int n = 0; if (++n <= 60) fprintf(stderr, "loopimp %s_ord%u from=0x%08X\n", ii->dll, ii->ordinal, ctx->r[14]);
    }
    int seen = harness->hle_count++;
    if (UNLIKELY(harness->stop_on_import) && seen >= harness->stop_after) {
        ctx->exit = EXIT_UNWIND;
        return;
    }
    if (LIKELY(harness->hle && import)) {
        if (import->fast_code) {
            import->fast_code(ctx);
            return;
        }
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

#ifdef NGA_FBDEV
#define NGA_FBDEV_RENDER
#include "nga_fbdev_shim.h"
#else
#include "gles_renderer.h"
#endif

static SDL_Window *nga_window;
static SDL_Gamepad *nga_gamepad;
static uint32_t nga_gp_stick_mask, gp_lstick_mask, gp_rstick_mask;
static int nga_pending_resize;
static uint32_t nga_last_present;
static int nga_window_failed;
static void hle_ret_lr(Context *ctx);
static void gles_nr_trampoline(Context *ctx) {
    gles_submit_nr_tris(ctx, hle_framebuffer, nga_fb_w, nga_fb_h);
    hle_ret_lr(ctx);
}

/* Exact closed-form 3D critically-damped spring: x'' + 2*w*x' + w^2*(x - tgt) = 0.
   Unconditionally stable, zero overshoot/oscillation, 100% framerate-independent. */
static void nga_crit_spring3(float cur[3], float vel[3], const float tgt[3], float omega, float dt) {
    if (dt <= 0.0f) return;
    float e_dt = expf(-omega * dt);
    for (int i = 0; i < 3; i++) {
        float e = cur[i] - tgt[i];
        float t = (vel[i] + omega * e) * dt;
        float nv = (vel[i] - omega * t) * e_dt;
        float nx = tgt[i] + (e + t) * e_dt;
        if (fabsf(nx - tgt[i]) < 1e-4f && fabsf(nv) < 1e-3f) {
            nx = tgt[i];
            nv = 0.0f;
        }
        cur[i] = nx;
        vel[i] = nv;
    }
}

/* Modern replacement for GameCamera::vfunc_2 (0x0002ECE8).
   The original game uses a 1D scalar speed `v` along `dir = normalize(tgt - cur)` with
   k=27.5, d=5.5. Whenever `v*dt > dist` (e.g. stopping after moving or rotating), the
   camera steps past `tgt`, flipping `dir` 180 deg while `v` stays positive, causing
   violent frame-to-frame ping-pong shaking. This uses a true 3D critically-damped
   vector spring with omega = 2*k/d (matching the original 0.20s steady-state lag). */
static void nga_smooth_camera_trampoline(Context *ctx) {
    uint32_t cam = ctx->r[0];
    uint32_t mode = guest_read32(cam + 0xE0u);
    uint32_t node = guest_read32(cam + 0xE4u);
    if (!mode || !node) { hle_ret_lr(ctx); return; }

    uint32_t gptr = guest_read32(guest_read32(0x0002F1F8u));
    float dt = gptr ? nga_read_f32(gptr + 0x3C4u) : nga_last_dt;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.1f) dt = 0.1f;

    uint8_t smooth_pos  = host_read8(ctx, cam + 0x114u);
    uint8_t smooth_look = host_read8(ctx, cam + 0x115u);
    uint8_t wall_clamp  = host_read8(ctx, cam + 0x116u);
    float k = nga_read_f32(cam + 0x100u);
    float d = nga_read_f32(cam + 0x104u);
    float omega = (k > 0.01f && d > 0.01f) ? (2.0f * k / d) : 10.0f;
    if (omega < 2.0f) omega = 2.0f;
    if (omega > 40.0f) omega = 40.0f;

    static uint32_t last_cam = 0;
    static uint64_t last_frame = 0;
    static float vel_pos[3] = {0}, vel_look[3] = {0};
    static float prev_pos[3] = {0}, prev_look[3] = {0};
    static int pos_valid = 0, look_valid = 0;

    if (cam != last_cam || nga_frame_count > last_frame + 2u) {
        vel_pos[0] = vel_pos[1] = vel_pos[2] = 0.0f;
        vel_look[0] = vel_look[1] = vel_look[2] = 0.0f;
        pos_valid = 0;
        look_valid = 0;
    }

    uint32_t orig_sp = ctx->r[13];
    uint32_t sp = orig_sp - 32u;
    ctx->r[13] = sp;

    /* 1. Camera position */
    float tgt_pos[3];
    if (!smooth_pos || !wall_clamp) {
        uint32_t vfn = guest_read32(guest_read32(mode) + 0x34u);
        hle_call_guest3(ctx, vfn, sp, mode, 0u);
        tgt_pos[0] = nga_read_f32(sp + 0u);
        tgt_pos[1] = nga_read_f32(sp + 4u);
        tgt_pos[2] = nga_read_f32(sp + 8u);
    } else {
        tgt_pos[0] = nga_read_f32(cam + 0xF4u);
        tgt_pos[1] = nga_read_f32(cam + 0xF8u);
        tgt_pos[2] = nga_read_f32(cam + 0xFCu);
    }

    float cur_pos[3];
    if (!smooth_pos) {
        cur_pos[0] = tgt_pos[0]; cur_pos[1] = tgt_pos[1]; cur_pos[2] = tgt_pos[2];
        vel_pos[0] = vel_pos[1] = vel_pos[2] = 0.0f;
        nga_write_f32(cam + 0x108u, 0.0f);
    } else {
        cur_pos[0] = nga_read_f32(node + 0x14u);
        cur_pos[1] = nga_read_f32(node + 0x24u);
        cur_pos[2] = nga_read_f32(node + 0x34u);
        if (pos_valid && (fabsf(cur_pos[0] - prev_pos[0]) > 2.0f ||
                          fabsf(cur_pos[1] - prev_pos[1]) > 2.0f ||
                          fabsf(cur_pos[2] - prev_pos[2]) > 2.0f)) {
            vel_pos[0] = vel_pos[1] = vel_pos[2] = 0.0f;
        }
        nga_crit_spring3(cur_pos, vel_pos, tgt_pos, omega, dt);
        float spd = sqrtf(vel_pos[0]*vel_pos[0] + vel_pos[1]*vel_pos[1] + vel_pos[2]*vel_pos[2]);
        nga_write_f32(cam + 0x108u, spd);
    }
    nga_write_f32(node + 0x14u, cur_pos[0]);
    nga_write_f32(node + 0x24u, cur_pos[1]);
    nga_write_f32(node + 0x34u, cur_pos[2]);
    prev_pos[0] = cur_pos[0]; prev_pos[1] = cur_pos[1]; prev_pos[2] = cur_pos[2];
    pos_valid = 1;

    /* 2. Camera look-at target */
    uint32_t vfn_look = guest_read32(guest_read32(mode) + 0x30u);
    hle_call_guest3(ctx, vfn_look, sp, mode, 0u);
    float tgt_look[3] = {
        nga_read_f32(sp + 0u), nga_read_f32(sp + 4u), nga_read_f32(sp + 8u)
    };

    float cur_look[3];
    if (!smooth_look) {
        cur_look[0] = tgt_look[0]; cur_look[1] = tgt_look[1]; cur_look[2] = tgt_look[2];
        vel_look[0] = vel_look[1] = vel_look[2] = 0.0f;
        nga_write_f32(cam + 0x10Cu, 0.0f);
    } else {
        cur_look[0] = nga_read_f32(cam + 0xE8u);
        cur_look[1] = nga_read_f32(cam + 0xECu);
        cur_look[2] = nga_read_f32(cam + 0xF0u);
        if (look_valid && (fabsf(cur_look[0] - prev_look[0]) > 2.0f ||
                           fabsf(cur_look[1] - prev_look[1]) > 2.0f ||
                           fabsf(cur_look[2] - prev_look[2]) > 2.0f)) {
            vel_look[0] = vel_look[1] = vel_look[2] = 0.0f;
        }
        nga_crit_spring3(cur_look, vel_look, tgt_look, omega, dt);
        float spd = sqrtf(vel_look[0]*vel_look[0] + vel_look[1]*vel_look[1] + vel_look[2]*vel_look[2]);
        nga_write_f32(cam + 0x10Cu, spd);
    }
    nga_write_f32(cam + 0xE8u, cur_look[0]);
    nga_write_f32(cam + 0xECu, cur_look[1]);
    nga_write_f32(cam + 0xF0u, cur_look[2]);
    prev_look[0] = cur_look[0]; prev_look[1] = cur_look[1]; prev_look[2] = cur_look[2];
    look_valid = 1;

    /* 3. Orient camera node using the game's LookAt helper (FUN_00084c7c). */
    guest_write32(sp + 16u, 0u);
    guest_write32(sp + 20u, 0x3F800000u);
    guest_write32(sp + 24u, 0u);
    hle_call_guest3(ctx, 0x00084C7Cu, node, cam + 0xE8u, sp + 16u);

    ctx->r[13] = orig_sp;
    last_cam = cam;
    last_frame = nga_frame_count;
    hle_ret_lr(ctx);
}

/* Pull target camera position back along (cam_pos - look_at) by nga_cam_dist_scale
   when the window aspect is wider than original 3:4 portrait, compensating for the
   vertical FOV reduction caused by capping horizontal FOV below NRenderer's clipper
   threshold. Because this wraps mode->vtable[13] (PlayerBall/Ball/GameObject
   getCameraPos), both modern smooth camera, original camera, and GameCamera's own
   wall-avoidance raycaster (0x2E8C4) automatically use the pulled-back position. */
static void nga_cam_pos_trampoline(Context *ctx) {
    uint32_t orig_fn = ctx->r[15] & ~1u;
    uint32_t out_pos = ctx->r[0];
    uint32_t obj = ctx->r[1];
    uint32_t saved_sp = ctx->r[13];

    nga_in_cam_pos_hook = 1;
    hle_call_guest3(ctx, orig_fn, out_pos, obj, 0u);
    nga_in_cam_pos_hook = 0;

    if (nga_keep_cam_dist && nga_cam_dist_scale > 1.001f &&
        out_pos >= 0x10000000u && obj >= HEAP_BASE && obj < HEAP_BASE + HEAP_SIZE) {
        uint32_t vt = guest_read32(obj);
        uint32_t look_fn = (vt >= 0x8000u && vt < 0x100000u) ? guest_read32(vt + 0x30u) : 0u;
        if (look_fn >= 0x8000u && look_fn < 0x100000u) {
            uint32_t sp = saved_sp - 32u;
            ctx->r[13] = sp;
            hle_call_guest3(ctx, look_fn, sp, obj, 0u);
            ctx->r[13] = saved_sp;

            float px = nga_read_f32(out_pos + 0u);
            float py = nga_read_f32(out_pos + 4u);
            float pz = nga_read_f32(out_pos + 8u);
            float lx = nga_read_f32(sp + 0u);
            float ly = nga_read_f32(sp + 4u);
            float lz = nga_read_f32(sp + 8u);

            float dx = px - lx, dy = py - ly, dz = pz - lz;
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > 1.0f && d2 < 1e10f) {
                float s = nga_cam_dist_scale;
                nga_write_f32(out_pos + 0u, lx + dx * s);
                nga_write_f32(out_pos + 4u, ly + dy * s);
                nga_write_f32(out_pos + 8u, lz + dz * s);
            }
        }
    }
    hle_ret_lr(ctx);
}

static uint32_t hle_call_guest4_ret(Context *ctx, uint32_t fn,
                                    uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3) {
    if (!fn) return 0u;
    uint32_t saved[16];
    memcpy(saved, ctx->r, sizeof(saved));
    uint8_t n = ctx->n, z = ctx->z, c = ctx->c, v = ctx->v, thumb = ctx->thumb, ex = (uint8_t)ctx->exit;
    int32_t budget = ctx->budget;
    ctx->r[0] = r0;
    ctx->r[1] = r1;
    ctx->r[2] = r2;
    ctx->r[3] = r3;
    ctx->r[14] = RETURN_SENTINEL;
    ctx->r[15] = fn & ~1u;
    ctx->thumb = (uint8_t)(fn & 1);
    ctx->exit = EXIT_NONE;
    ctx->budget = 2147483647;
    Code code = ctx->host->lookup(ctx, fn | (fn & 1));
    if (code) {
        code(ctx);
        while (ctx->exit == EXIT_NONE && ctx->r[15] != RETURN_SENTINEL) {
            Code next = ctx->host->lookup(ctx, ctx->r[15] | ctx->thumb);
            if (!next) break;
            next(ctx);
        }
    }
    uint32_t ret = ctx->r[0];
    memcpy(ctx->r, saved, sizeof(saved));
    ctx->n = n; ctx->z = z; ctx->c = c; ctx->v = v; ctx->thumb = thumb; ctx->exit = ex;
    ctx->budget = budget;
    return ret;
}

static uint32_t nga_get_settings_ptr(void) {
    uint32_t app = guest_read32(0x00400058u);
    if (app < HEAP_BASE || app >= HEAP_BASE + HEAP_SIZE) return 0u;
    uint32_t s = guest_read32(app + 0x3DCu);
    if (s < HEAP_BASE || s >= HEAP_BASE + HEAP_SIZE) return 0u;
    return s;
}

/* Independent Bounce Touch branch progression (0..5), stored in bt_progress.sav
   alongside settings.sav. Unlocks D_bt01 + road_bt01 once BBV Level 2 is beaten
   (settings->current_normal_level >= 3), then D_bt02..05 + road_bt02..05 one by one
   without advancing or colliding with BBV's current_normal_level (1..12). */
static int nga_bt_progress = 0;
static int nga_bt_progress_loaded = 0;
static int nga_active_bt_level = 0; /* 1..5 while playing D_bt01..D_bt05 */

static int nga_bt_progress_path(char *out, size_t out_cap) {
    const char *dis = getenv("NGA_SAVE_DISABLE");
    if (dis && dis[0] && dis[0] != '0') return 0;
    char dir[3072];
    const char *env_dir = getenv("NGA_SAVE_DIR");
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    const char *appdata = getenv("APPDATA");
    if (env_dir && env_dir[0]) {
        snprintf(dir, sizeof(dir), "%s", env_dir);
    } else if (xdg && xdg[0]) {
        snprintf(dir, sizeof(dir), "%s/bounce-boing-voyage/saves", xdg);
    } else if (home && home[0]) {
        snprintf(dir, sizeof(dir), "%s/.local/share/bounce-boing-voyage/saves", home);
    } else if (appdata && appdata[0]) {
        snprintf(dir, sizeof(dir), "%s/BounceBoingTouchVoyage/saves", appdata);
    } else {
        snprintf(dir, sizeof(dir), "saves");
    }
    if (nga_mkdirs(dir) != 0) return 0;
    snprintf(out, out_cap, "%s/bt_progress.sav", dir);
    return 1;
}

static void nga_bt_progress_load(void) {
    if (nga_bt_progress_loaded) return;
    nga_bt_progress_loaded = 1;
    nga_bt_progress = 0;
    char path[4096];
    if (!nga_bt_progress_path(path, sizeof(path))) return;
    FILE *fh = fopen(path, "r");
    if (!fh) return;
    int v = 0;
    if (fscanf(fh, "%d", &v) == 1) {
        if (v < 0) v = 0;
        if (v > 5) v = 5;
        nga_bt_progress = v;
    }
    fclose(fh);
}

static void nga_bt_progress_save(void) {
    char path[4096], tmp[4112];
    if (!nga_bt_progress_path(path, sizeof(path))) return;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fh = fopen(tmp, "w");
    if (!fh) return;
    int ok = (fprintf(fh, "%d\n", nga_bt_progress) > 0);
    if (fflush(fh) != 0) ok = 0;
    if (fclose(fh) != 0) ok = 0;
    if (ok) nga_replace_file(tmp, path);
    else remove(tmp);
}

static void nga_bt_reset_progress(void) {
    nga_bt_progress = 0;
    nga_bt_progress_loaded = 1;
    nga_active_bt_level = 0;
    char path[4096];
    if (nga_bt_progress_path(path, sizeof(path))) unlink(path);
}

static int nga_bt_read_node_name(Context *ctx, uint32_t node, char *out, size_t cap) {
    static uint32_t name_buf = 0u;
    if (!out || cap < 2u || node < HEAP_BASE || node >= HEAP_BASE + HEAP_SIZE) {
        if (out && cap) out[0] = 0;
        return 0;
    }
    if (!name_buf) {
        name_buf = hle_alloc((Harness *)ctx->user, 64u);
        if (!name_buf) { out[0] = 0; return 0; }
    }
    uint32_t n = (cap > 63u) ? 63u : (uint32_t)(cap - 1u);
    host_write8(ctx, name_buf, 0u);
    hle_call_guest4_ret(ctx, 0x000651C8u, node + 0x4Cu, name_buf, n, 0u);
    size_t i = 0;
    while (i < n) {
        uint8_t c = host_read8(ctx, name_buf + (uint32_t)i);
        if (!c) break;
        out[i++] = (char)c;
    }
    out[i] = 0;
    return (int)i;
}

static void nga_bt_set_node_prims_alpha(Context *ctx, uint32_t node, uint32_t alpha_arg) {
    if (node < HEAP_BASE || node >= HEAP_BASE + HEAP_SIZE) return;
    if ((host_read16(ctx, node + 0x38u) & 0x1F0u) != 0x70u) return;
    uint32_t nprims = guest_read32(node + 0x7Cu);
    uint32_t prims = guest_read32(node + 0x78u);
    if (prims < HEAP_BASE || prims >= HEAP_BASE + HEAP_SIZE || nprims == 0u || nprims > 64u) return;
    for (uint32_t i = 0; i < nprims; i++) {
        uint32_t prim = guest_read32(prims + i * 4u);
        if (prim < HEAP_BASE || prim >= HEAP_BASE + HEAP_SIZE) continue;
        uint32_t vtbl = guest_read32(prim);
        if (vtbl == 0u) continue;
        uint32_t fn = guest_read32(vtbl + 0x1Cu);
        if (fn == 0u) continue;
        hle_call_guest4_ret(ctx, fn, prim, alpha_arg, 0u, 0u);
    }
}

static uint32_t nga_bt_next_node(uint32_t cur, uint32_t root) {
    if (cur < HEAP_BASE || cur >= HEAP_BASE + HEAP_SIZE) return 0u;
    uint32_t child = guest_read32(cur + 0x40u);
    if (child >= HEAP_BASE && child < HEAP_BASE + HEAP_SIZE) return child;
    while (cur != root && cur >= HEAP_BASE && cur < HEAP_BASE + HEAP_SIZE) {
        uint32_t sib = guest_read32(cur + 0x44u);
        if (sib >= HEAP_BASE && sib < HEAP_BASE + HEAP_SIZE) return sib;
        cur = guest_read32(cur + 0x3Cu);
    }
    return 0u;
}

static void nga_bt_set_subtree_alpha(Context *ctx, uint32_t root, uint32_t alpha_arg) {
    uint32_t cur = root;
    int guard = 0;
    while (cur && guard++ < 512) {
        nga_bt_set_node_prims_alpha(ctx, cur, alpha_arg);
        cur = nga_bt_next_node(cur, root);
    }
}

static int nga_bt_node_index(const char *nm, const char *prefix) {
    size_t pl = strlen(prefix);
    if (strncmp(nm, prefix, pl) != 0) return 0;
    if (nm[pl] >= '1' && nm[pl] <= '5' && nm[pl + 1] == 0) return nm[pl] - '0';
    return 0;
}

static int nga_bt_is_branch_node_name(const char *nm) {
    return !strcmp(nm, "D_skybean02") || nga_bt_node_index(nm, "D_bt0") > 0;
}

/* BT nodes carry level=101..105 for the progression hook above, but guest
   WorldMap::vfunc_6/vfunc_3 map node level -> sky area index
   (<5 -> 0x14 skybean, 5..8 -> 0x15, >=9 -> 0x16 hypno), so standing on a
   BT node selects the hypno sky. Force the skybean area while the current
   node is a BT node. Fields: +0x6C area target, +0x68 area current
   (vfunc_4 copies 0x6C -> 0x68 per frame). */
static void nga_bt_fix_worldmap_bg(Context *ctx, uint32_t worldmap) {
    if (worldmap < HEAP_BASE || worldmap >= HEAP_BASE + HEAP_SIZE) return;
    uint32_t cur_node = guest_read32(worldmap + 0x48u);
    char nm[64];
    if (cur_node >= HEAP_BASE && cur_node < HEAP_BASE + HEAP_SIZE &&
        nga_bt_read_node_name(ctx, cur_node, nm, sizeof(nm)) > 0 &&
        nga_bt_node_index(nm, "D_bt0") > 0) {
        guest_write32(worldmap + 0x68u, 0x14u);
        guest_write32(worldmap + 0x6Cu, 0x14u);
    }
}

static void nga_apply_bt_worldmap_locks(Context *ctx, uint32_t worldmap, uint32_t real_norm) {
    if (worldmap < HEAP_BASE || worldmap >= HEAP_BASE + HEAP_SIZE) return;
    nga_bt_fix_worldmap_bg(ctx, worldmap);
    uint32_t root = guest_read32(worldmap + 0x3Cu);
    if (root < HEAP_BASE || root >= HEAP_BASE + HEAP_SIZE) return;
    nga_bt_progress_load();
    uint32_t cur = root;
    int guard = 0;
    while (cur && guard++ < 1024) {
        char nm[64];
        if (nga_bt_read_node_name(ctx, cur, nm, sizeof(nm)) > 0) {
            int bi = nga_bt_node_index(nm, "D_bt0");
            int ri = nga_bt_node_index(nm, "road_bt0");
            if (bi > 0) {
                int unlocked = nga_cheat_all_levels || (real_norm >= 3u && nga_bt_progress >= (bi - 1));
                nga_bt_set_subtree_alpha(ctx, cur, unlocked ? 0xFFFFFFFFu : 25u);
            } else if (ri > 0) {
                int unlocked = nga_cheat_all_levels || (real_norm >= 3u && nga_bt_progress >= (ri - 1));
                nga_bt_set_node_prims_alpha(ctx, cur, unlocked ? 0xFFFFFFFFu : 25u);
            }
        }
        cur = nga_bt_next_node(cur, root);
    }
}

static void nga_guard_bt_progress(Context *ctx) {
    uint32_t app = guest_read32(0x00400058u);
    if (app < HEAP_BASE || app >= HEAP_BASE + HEAP_SIZE) return;
    uint32_t gfm = guest_read32(app + 0x270u);
    if (gfm < HEAP_BASE || gfm >= HEAP_BASE + HEAP_SIZE) return;
    uint32_t settings = guest_read32(app + 0x3DCu);
    if (settings < HEAP_BASE || settings >= HEAP_BASE + HEAP_SIZE) settings = 0u;
    nga_bt_progress_load();

    /* Reset BT progress only on a live New Game / Reset transition (cur_norm drops
       from >= 2 to 0), never during boot before settings.sav loads or during normal
       save-file delete+rewrite. */
    static uint32_t last_seen_norm = 0u;
    if (settings && !nga_all_forms_spoofed && !nga_in_all_levels_hook) {
        uint32_t cur_norm = guest_read32(settings + 0x90u);
        if (last_seen_norm >= 2u && cur_norm == 0u) {
            nga_bt_reset_progress();
        }
        if (cur_norm > 0u && cur_norm <= 12u) {
            last_seen_norm = cur_norm;
        }
    }

    uint32_t lvl = guest_read32(gfm + 0x10u);
    if (lvl >= 101u && lvl <= 105u) {
        nga_active_bt_level = (int)(lvl - 100u);
        /* Clear gfm+0x10 immediately so f_000300FC's level-complete check
           (settings->current_normal_level <= gfm+0x10) never modifies BBV progress. */
        guest_write32(gfm + 0x10u, 0u);
    }

    if (nga_active_bt_level > 0) {
        int completed = (host_read8(ctx, gfm + 0x1Au) != 0);
        if (!completed) {
            static const uint32_t q_offs[2] = { 0x10Cu, 0x118u };
            for (int qi = 0; qi < 2 && !completed; qi++) {
                uint32_t ptr = guest_read32(gfm + q_offs[qi]);
                uint32_t cnt = guest_read32(gfm + q_offs[qi] + 4u);
                if (ptr < HEAP_BASE || ptr >= HEAP_BASE + HEAP_SIZE || cnt == 0u || cnt > 64u) continue;
                for (uint32_t i = 0; i < cnt; i++) {
                    uint32_t ea = ptr + i * 12u;
                    if (ea + 4u > HEAP_BASE + HEAP_SIZE) break;
                    if (guest_read32(ea) == 0x15u) { completed = 1; break; }
                }
            }
        }
        if (completed) {
            if (nga_active_bt_level > nga_bt_progress) {
                nga_bt_progress = nga_active_bt_level;
                nga_bt_progress_save();
            }
            nga_active_bt_level = 0;
        }
    }
}

/* Non-destructive All Levels Unlocked: temporarily spoof settings->current_normal_level (105)
   and current_score_level (3) ONLY inside WorldMap/Menu read-only UI/navigation functions,
   restoring the real progress immediately on return so settings.sav is never overwritten.
   Also enforces independent Bounce Touch branch locks/unlocks (D_bt01..05, road_bt01..05). */
static void nga_all_levels_trampoline(Context *ctx) {
    static int last_worldmap_state = -1;
    static int last_bt_prog = -1;
    static uint32_t last_worldmap_obj = 0u;
    static uint64_t last_worldmap_frame = 0u;
    uint32_t orig_fn = ctx->r[15] & ~1u;
    uint32_t a0 = ctx->r[0], a1 = ctx->r[1], a2 = ctx->r[2], a3 = ctx->r[3];
    uint32_t settings = nga_get_settings_ptr();
    uint32_t orig_norm = 0u, orig_score = 0u, real_norm = 0u;
    int spoofed = 0;

    nga_bt_progress_load();
    if (settings) {
        if (nga_all_forms_spoofed) {
            orig_norm = nga_all_forms_orig_norm;
            nga_all_forms_spoofed = 0;
        } else {
            orig_norm = guest_read32(settings + 0x90u);
        }
        orig_score = guest_read32(settings + 0x94u);
        real_norm = orig_norm;
    }

    nga_in_all_levels_hook = 1;
    if (nga_cheat_all_levels && settings) {
        guest_write32(settings + 0x90u, 105u);
        guest_write32(settings + 0x94u, 3u);
        spoofed = 1;
    } else if (orig_fn == 0x000555BCu && settings && real_norm >= 3u &&
               a0 >= HEAP_BASE && a0 < HEAP_BASE + HEAP_SIZE) {
        /* When standing on D_skybean02 or any D_bt01..05 after finishing BBV Level 2,
           allow navigating into unlocked Bounce Touch levels (101..101+bt_progress)
           without affecting BBV levels (all adjacent BBV nodes are <= 3 <= real_norm). */
        uint32_t cur_node = guest_read32(a0 + 0x48u);
        char cur_nm[64];
        if (cur_node >= HEAP_BASE && cur_node < HEAP_BASE + HEAP_SIZE &&
            nga_bt_read_node_name(ctx, cur_node, cur_nm, sizeof(cur_nm)) > 0 &&
            nga_bt_is_branch_node_name(cur_nm)) {
            uint32_t bt_cap = 101u + (uint32_t)nga_bt_progress;
            if (bt_cap > 105u) bt_cap = 105u;
            guest_write32(settings + 0x90u, bt_cap);
            spoofed = 1;
        }
    }

    if (orig_fn == 0x000560C0u) nga_bt_fix_worldmap_bg(ctx, a0);
    uint32_t ret = hle_call_guest4_ret(ctx, orig_fn, a0, a1, a2, a3);

    /* Ensure Bounce Touch nodes/roads reflect independent progression immediately
       whenever f_000560C0 runs directly or via WorldMap refresh. */
    if (orig_fn == 0x000560C0u && a0 >= HEAP_BASE && a0 < HEAP_BASE + HEAP_SIZE) {
        nga_apply_bt_worldmap_locks(ctx, a0, real_norm);
    } else if (orig_fn == 0x000555BCu && a0 >= HEAP_BASE && a0 < HEAP_BASE + HEAP_SIZE) {
        if (last_worldmap_state != nga_cheat_all_levels ||
            last_bt_prog != nga_bt_progress ||
            last_worldmap_obj != a0 ||
            nga_frame_count > last_worldmap_frame + 2u) {
            last_worldmap_state = nga_cheat_all_levels;
            last_bt_prog = nga_bt_progress;
            last_worldmap_obj = a0;
            nga_active_bt_level = 0; /* back on WorldMap without completing */
            hle_call_guest4_ret(ctx, 0x000560C0u, a0, 0u, 0u, 1u);
            nga_apply_bt_worldmap_locks(ctx, a0, real_norm);
        }
        last_worldmap_frame = nga_frame_count;
    }
    nga_in_all_levels_hook = 0;

    if (spoofed) {
        guest_write32(settings + 0x90u, orig_norm);
        guest_write32(settings + 0x94u, orig_score);
    }
    /* Capture gfm+0x10 == 101..105 right away if Play started loading a BT level. */
    nga_guard_bt_progress(ctx);
    ctx->r[0] = ret;
    hle_ret_lr(ctx);
}

/* Helper: returns active GameScene* when in live gameplay, else 0. */
static uint32_t nga_get_game_scene_ptr(void) {
    uint32_t app = guest_read32(0x00400058u);
    if (app < HEAP_BASE || app >= HEAP_BASE + HEAP_SIZE) return 0u;
    uint32_t gfm = guest_read32(app + 0x270u);
    if (gfm < HEAP_BASE || gfm >= HEAP_BASE + HEAP_SIZE) return 0u;
    uint32_t nsc = guest_read32(gfm + 0x128u);
    uint32_t sarr = guest_read32(gfm + 0x124u);
    if (nsc == 0 || sarr < HEAP_BASE || sarr >= HEAP_BASE + HEAP_SIZE) return 0u;
    uint32_t top = guest_read32(sarr + (nsc - 1u) * 4u);
    uint32_t game_sc = guest_read32(gfm + 0x13Cu);
    if (top != 0u && top == game_sc && game_sc >= HEAP_BASE && game_sc < HEAP_BASE + HEAP_SIZE)
        return game_sc;
    return 0u;
}

static int nga_in_all_forms_hook = 0;

/* Sync GameScene's "openballforms" trigger variable (used by bounce.hgr's T_unlink_all
   and T_changeback: a01=greater,openballforms,1) so visual model swaps work immediately
   when ALL LEVELS/FORMS is ON (even if loaded from a save with current_normal_level<=4). */
static void nga_sync_openballforms(Context *ctx, uint32_t game_sc, float want_forms) {
    static uint32_t af_str_buf = 0u;
    if (!game_sc) return;
    if (!af_str_buf) {
        af_str_buf = hle_alloc((Harness *)ctx->user, 32u);
        if (!af_str_buf) return;
        const char *k = "openballforms";
        for (size_t i = 0; i <= 13u; i++) {
            host_write8(ctx, af_str_buf + (uint32_t)i, (uint8_t)k[i]);
        }
    }
    uint32_t tmp_str = af_str_buf + 24u;
    union { float f; uint32_t u; } fv;
    fv.f = want_forms;
    nga_in_all_forms_hook = 1;
    guest_write32(tmp_str, 0xFFFFFFFFu);
    hle_call_guest4_ret(ctx, 0x00064DD0u, tmp_str, af_str_buf, 0u, 0u);
    hle_call_guest4_ret(ctx, 0x00027518u, game_sc, tmp_str, fv.u, 0u);
    hle_call_guest4_ret(ctx, 0x00065020u, tmp_str, 0u, 0u, 0u);
    nga_in_all_forms_hook = 0;
}

static int32_t nga_count_pending_death_events(void) {
    uint32_t app = guest_read32(0x00400058u);
    if (app < HEAP_BASE || app >= HEAP_BASE + HEAP_SIZE) return 0;
    uint32_t gfm = guest_read32(app + 0x270u);
    if (gfm < HEAP_BASE || gfm >= HEAP_BASE + HEAP_SIZE) return 0;
    static const uint32_t q_offs[2] = { 0x10Cu, 0x118u };
    int32_t n16 = 0;
    for (int qi = 0; qi < 2; qi++) {
        uint32_t ptr = guest_read32(gfm + q_offs[qi]);
        uint32_t cnt = guest_read32(gfm + q_offs[qi] + 4u);
        if (ptr < HEAP_BASE || ptr >= HEAP_BASE + HEAP_SIZE || cnt == 0u || cnt > 64u) continue;
        for (uint32_t i = 0; i < cnt; i++) {
            uint32_t ea = ptr + i * 12u;
            if (ea + 4u > HEAP_BASE + HEAP_SIZE) break;
            if (guest_read32(ea) == 0x16u) n16++;
        }
    }
    return n16;
}

static void nga_guard_lock_lives_event(void) {
    if (!nga_cheat_inf_health) {
        nga_locked_lives = -1;
        return;
    }
    uint32_t settings = nga_get_settings_ptr();
    if (!settings) return;
    int32_t cur = (int32_t)guest_read32(settings + 0x98u);
    if (nga_locked_lives < 1) {
        if (cur > 0 && cur <= 99) nga_locked_lives = cur;
    }
    int32_t n16 = nga_count_pending_death_events();
    if (n16 > 0) {
        int32_t need = n16 + 1;
        if (need > 99) need = 99;
        if (cur < need) guest_write32(settings + 0x98u, (uint32_t)need);
    } else if (nga_locked_lives >= 1 && cur != nga_locked_lives) {
        guest_write32(settings + 0x98u, (uint32_t)nga_locked_lives);
    }
}

/* Keep DeathScene's displayed lives (+0x50) locked and prevent Game Over when
   LOCK HEALTH is ON (including when locked at 1 life, where L_00032504 checks
   lives - 1 <= 0 after DeathScene enqueues event 0x16 into gfm+0x10C). */
static void nga_death_scene_trampoline(Context *ctx) {
    uint32_t orig_fn = ctx->r[15] & ~1u;
    uint32_t a0 = ctx->r[0], a1 = ctx->r[1], a2 = ctx->r[2], a3 = ctx->r[3];
    nga_in_death_scene_hook = 1;
    uint32_t ret = hle_call_guest4_ret(ctx, orig_fn, a0, a1, a2, a3);
    nga_in_death_scene_hook = 0;
    if (nga_cheat_inf_health && a0 >= HEAP_BASE && a0 < HEAP_BASE + HEAP_SIZE) {
        nga_guard_lock_lives_event();
        uint32_t settings = nga_get_settings_ptr();
        if (settings) {
            uint32_t lives = (nga_locked_lives >= 1) ? (uint32_t)nga_locked_lives
                                                     : guest_read32(settings + 0x98u);
            guest_write32(a0 + 0x50u, lives);
        }
    }
    ctx->r[0] = ret;
    hle_ret_lr(ctx);
}

static int nga_in_tut_hook = 0;
static const char *nga_gp_btn_name(int btn);

/* Context-aware replacement for Resources::getString(key) (0x0004F8DC) and
   LocEntry::format (0x00050D80, also tail-called by getString(index) 0x0004F8AC),
   which formats in-game tutorial/guiding strings containing ${KEYS_MOVE},
   ${KEY_JUMP}, ${KEY_FORMCHANGE}, ${KEYS_CANNON}, and ${KEYS_WORLDMAP} based on
   the active platform (PC keyboard-only vs Android control schemes/gamepad),
   using the bitmap font's native icon glyphs. */
static void nga_tutorial_text_trampoline(Context *ctx) {
    uint32_t orig_fn = ctx->r[15] & ~1u;
    uint32_t a0 = ctx->r[0], a1 = ctx->r[1];
    nga_in_tut_hook = 1;

    uint32_t str_node = 0u;
    if (orig_fn == 0x0004F8DCu) {
        str_node = hle_call_guest4_ret(ctx, 0x00051B58u, a0 + 0x90u, a1, 0, 0);
        if (!str_node) {
            nga_in_tut_hook = 0;
            ctx->r[0] = a0 + 0xA0u;
            hle_ret_lr(ctx);
            return;
        }
    } else {
        str_node = a0;
        if (!str_node) {
            nga_in_tut_hook = 0;
            ctx->r[0] = 0u;
            hle_ret_lr(ctx);
            return;
        }
    }

    int32_t sid = (int32_t)guest_read32(str_node);
    uint32_t mgr = guest_read32(0x00400234u);
    uint32_t tab = (mgr >= HEAP_BASE && mgr < HEAP_BASE + HEAP_SIZE) ? guest_read32(mgr + 0x1A4u) : 0u;
    uint32_t cstr = (tab && sid >= 0) ? guest_read32(tab + (uint32_t)sid * 4u) : 0u;
    char raw[384];
    int raw_len = 0;
    if (cstr) {
        while (raw_len < (int)sizeof(raw) - 1) {
            uint8_t ch = host_read8(ctx, cstr + (uint32_t)raw_len);
            if (!ch) break;
            raw[raw_len++] = (char)ch;
        }
    }
    raw[raw_len] = '\0';

    char *p_open = strstr(raw, "${");
    char *p_close = p_open ? strchr(p_open + 2, '}') : NULL;
    if (!p_open || !p_close) {
        /* Matches original L_00050DB8 -> L_00050F0C: return str_node (+0, raw_str). */
        nga_in_tut_hook = 0;
        ctx->r[0] = str_node;
        hle_ret_lr(ctx);
        return;
    }

    char tok[64];
    size_t tlen = (size_t)(p_close - (p_open + 2));
    if (tlen >= sizeof(tok)) tlen = sizeof(tok) - 1;
    memcpy(tok, p_open + 2, tlen);
    tok[tlen] = '\0';

    char rep[96], jump_rep[48];
    rep[0] = '\0';
    jump_rep[0] = '\0';
    int is_move   = !strcmp(tok, "KEYS_MOVE");
    int is_cannon = !strcmp(tok, "KEYS_CANNON");
    int is_jump   = !strcmp(tok, "KEY_JUMP");
    int is_form   = !strcmp(tok, "KEY_FORMCHANGE");
    int is_wmap   = !strcmp(tok, "KEYS_WORLDMAP");

#ifdef __ANDROID__
    if (nga_last_input_is_gamepad) {
        if (nga_gp_bind[4] == SDL_GAMEPAD_BUTTON_SOUTH)
            snprintf(jump_rep, sizeof(jump_rep), "\xE2\x86\x95 (A)");
        else
            snprintf(jump_rep, sizeof(jump_rep), "\xE2\x86\x95 [%s]", nga_gp_btn_name(nga_gp_bind[4]));

        if (is_move || is_cannon || is_wmap) {
            snprintf(rep, sizeof(rep), "L-Stick / \xE2\x96\xB2\xE2\x96\xBC\xE2\x97\x84\xE2\x96\xBA");
        } else if (is_jump) {
            snprintf(rep, sizeof(rep), "%s", jump_rep);
        } else if (is_form) {
            if (nga_gp_bind[5] == SDL_GAMEPAD_BUTTON_EAST)
                snprintf(rep, sizeof(rep), "\xE2\x80\xBC (B)");
            else
                snprintf(rep, sizeof(rep), "\xE2\x80\xBC [%s]", nga_gp_btn_name(nga_gp_bind[5]));
        }
    } else {
        if (nga_touch_mode == 0)
            snprintf(jump_rep, sizeof(jump_rep), "\xE2\x86\x95 Double Tap");
        else
            snprintf(jump_rep, sizeof(jump_rep), "\xE2\x86\x95 Jump Icon");

        if (is_move) {
            if (nga_touch_mode == 0) snprintf(rep, sizeof(rep), "\xE2\x97\x8F Drag Finger");
            else if (nga_touch_mode == 1) snprintf(rep, sizeof(rep), "\xE2\x97\x8F Left Stick");
            else snprintf(rep, sizeof(rep), "\xE2\x97\x84\xE2\x96\xBA Tilt Phone");
        } else if (is_cannon) {
            if (nga_touch_mode == 0) snprintf(rep, sizeof(rep), "\xE2\x97\x8F Drag Finger");
            else if (nga_touch_mode == 1) snprintf(rep, sizeof(rep), "\xE2\x97\x8F Left Stick");
            else snprintf(rep, sizeof(rep), "\xE2\x96\xB2\xE2\x96\xBC\xE2\x97\x84\xE2\x96\xBA Tilt Phone");
        } else if (is_jump) {
            snprintf(rep, sizeof(rep), "%s", jump_rep);
        } else if (is_form) {
            if (nga_touch_mode == 0) snprintf(rep, sizeof(rep), "\xE2\x80\xBC 2-Finger Tap");
            else snprintf(rep, sizeof(rep), "\xE2\x80\xBC Form Icon");
        } else if (is_wmap) {
            snprintf(rep, sizeof(rep), "\xE2\x97\x84\xE2\x96\xBA Swipe / Tap");
        }
    }
#elif defined(NGA_RU)
    snprintf(jump_rep, sizeof(jump_rep), "[%s]", nga_gp_btn_name(nga_gp_bind[4]));
    if (is_move || is_wmap) snprintf(rep, sizeof(rep), "левый стик или крестовина");
    else if (is_cannon) snprintf(rep, sizeof(rep), "левого стика");
    else if (is_jump) snprintf(rep, sizeof(rep), "%s", jump_rep);
    else if (is_form) snprintf(rep, sizeof(rep), "[%s]", nga_gp_btn_name(nga_gp_bind[5]));
#elif defined(__vita__)
    snprintf(jump_rep, sizeof(jump_rep), "[%s]", nga_gp_btn_name(nga_gp_bind[4]));
    if (is_move || is_cannon || is_wmap) snprintf(rep, sizeof(rep), "L-Stick / D-Pad");
    else if (is_jump) snprintf(rep, sizeof(rep), "%s", jump_rep);
    else if (is_form) snprintf(rep, sizeof(rep), "[%s]", nga_gp_btn_name(nga_gp_bind[5]));
#else
    /* PC: keyboard-only tutorial prompts with native icon glyphs. */
    {
        const char *kj = SDL_GetScancodeName((SDL_Scancode)nga_kb_bind[4]);
        snprintf(jump_rep, sizeof(jump_rep), "\xE2\x86\x95 [%s]", (kj && kj[0]) ? kj : "Space");
    }
    if (is_move || is_cannon || is_wmap) {
        if (nga_kb_bind[0] == SDL_SCANCODE_UP && nga_kb_bind[1] == SDL_SCANCODE_DOWN &&
            nga_kb_bind[2] == SDL_SCANCODE_LEFT && nga_kb_bind[3] == SDL_SCANCODE_RIGHT) {
            snprintf(rep, sizeof(rep), "\xE2\x96\xB2\xE2\x96\xBC\xE2\x97\x84\xE2\x96\xBA");
        } else if (nga_kb_bind[0] == SDL_SCANCODE_W && nga_kb_bind[1] == SDL_SCANCODE_S &&
                   nga_kb_bind[2] == SDL_SCANCODE_A && nga_kb_bind[3] == SDL_SCANCODE_D) {
            snprintf(rep, sizeof(rep), "\xE2\x96\xB2\xE2\x96\xBC\xE2\x97\x84\xE2\x96\xBA / [W][A][S][D]");
        } else {
            const char *k0 = SDL_GetScancodeName((SDL_Scancode)nga_kb_bind[0]);
            const char *k1 = SDL_GetScancodeName((SDL_Scancode)nga_kb_bind[1]);
            const char *k2 = SDL_GetScancodeName((SDL_Scancode)nga_kb_bind[2]);
            const char *k3 = SDL_GetScancodeName((SDL_Scancode)nga_kb_bind[3]);
            snprintf(rep, sizeof(rep), "[%s][%s][%s][%s]",
                     k0 ? k0 : "U", k1 ? k1 : "D", k2 ? k2 : "L", k3 ? k3 : "R");
        }
    } else if (is_jump) {
        snprintf(rep, sizeof(rep), "%s", jump_rep);
    } else if (is_form) {
        const char *kf = SDL_GetScancodeName((SDL_Scancode)nga_kb_bind[5]);
        snprintf(rep, sizeof(rep), "\xE2\x80\xBC [%s]", (kf && kf[0]) ? kf : "C");
    }
#endif

    if (!rep[0]) {
        uint32_t ret = hle_call_guest4_ret(ctx, 0x00050D80u, str_node, 0, 0, 0);
        nga_in_tut_hook = 0;
        ctx->r[0] = ret;
        hle_ret_lr(ctx);
        return;
    }

    char out[480];
    {
        size_t pre_len = (size_t)(p_open - raw);
        if (pre_len > 200) pre_len = 200;
        snprintf(out, sizeof(out), "%.*s%s%s", (int)pre_len, raw, rep, p_close + 1);
    }
    if (is_cannon && jump_rep[0]) {
#ifdef NGA_RU
        if (strstr(out, "Прицельтесь"))
            snprintf(out, sizeof(out), "Прицел - левый стик. Выстрел - %s.", jump_rep);
#endif
        char *pj = strstr(out, "Shoot with jump key.");
        if (pj) {
            char tmp[480];
            size_t pref = (size_t)(pj - out);
            snprintf(tmp, sizeof(tmp), "%.*sShoot with %s.%s", (int)pref, out, jump_rep, pj + 20);
            snprintf(out, sizeof(out), "%s", tmp);
        }
    }

    static uint32_t tut_scratch = 0u;
    if (!tut_scratch) tut_scratch = hle_alloc((Harness *)ctx->user, 512u);

    size_t olen = strlen(out);
    if (olen > 490) olen = 490;
    for (size_t i = 0; i <= olen; i++) host_write8(ctx, tut_scratch + (uint32_t)i, (uint8_t)out[i]);
    uint32_t tmp_str = tut_scratch + 496u;
    guest_write32(tmp_str, 0xFFFFFFFFu);
    hle_call_guest4_ret(ctx, 0x00064DD0u, tmp_str, tut_scratch, 0, 0);
    hle_call_guest4_ret(ctx, 0x00065070u, str_node + 4u, tmp_str, 0, 0);
    hle_call_guest4_ret(ctx, 0x00065020u, tmp_str, 0, 0, 0);

    nga_in_tut_hook = 0;
    ctx->r[0] = str_node + 4u;
    hle_ret_lr(ctx);
}

/* Multiply PlayerBall jump impulse directly inside PlayerBall::jump (0x0004B4B0),
   since ActiveGameObject::applyForce (0x000CE418) is called directly rather than via host_lookup. */
static void nga_jump_trampoline(Context *ctx) {
    uint32_t orig_fn = ctx->r[15] & ~1u;
    uint32_t a0 = ctx->r[0], a1 = ctx->r[1], a2 = ctx->r[2], a3 = ctx->r[3];
    int valid = (nga_cheat_jump_mult > 10 && a0 >= HEAP_BASE && a0 < HEAP_BASE + HEAP_SIZE);
    float fy0 = valid ? nga_read_f32(a0 + 0xFCu) : 0.0f;
    nga_in_jump_hook = 1;
    uint32_t ret = hle_call_guest4_ret(ctx, orig_fn, a0, a1, a2, a3);
    nga_in_jump_hook = 0;
    if (valid) {
        float fy1 = nga_read_f32(a0 + 0xFCu);
        float dfy = fy1 - fy0;
        if (dfy > 10.0f) {
            nga_write_f32(a0 + 0xFCu, fy0 + dfy * ((float)nga_cheat_jump_mult * 0.1f));
        }
    }
    ctx->r[0] = ret;
    hle_ret_lr(ctx);
}

/* Temporarily scale PlayerBall maxSpeed (+0x1E8) and moveSpeedCap (+0x15C) during
   PlayerBall::vfunc_2 (0x00048E20) and Game::vfunc_3 (0x000286C0), restoring immediately. */
static void nga_speed_cap_trampoline(Context *ctx) {
    uint32_t orig_fn = ctx->r[15] & ~1u;
    uint32_t a0 = ctx->r[0], a1 = ctx->r[1], a2 = ctx->r[2], a3 = ctx->r[3];
    uint32_t ball = 0u;
    if (orig_fn == 0x00048E20u) {
        ball = a0;
    } else if (orig_fn == 0x000286C0u && a0 >= HEAP_BASE && a0 < HEAP_BASE + HEAP_SIZE) {
        ball = guest_read32(a0 + 0xE4u);
    }
    uint32_t orig_15c = 0u, orig_1e8 = 0u;
    int scaled = 0;
    int is_game_tick = (orig_fn == 0x000286C0u && ball >= HEAP_BASE && ball < HEAP_BASE + HEAP_SIZE);
    int track_jump = (is_game_tick && nga_cheat_jump_mult > 10);
    int track_touch_move = (is_game_tick && nga_touch_moving && guest_read32(a0 + 0x110u) <= 1u);
    float fx0 = track_touch_move ? nga_read_f32(ball + 0xF8u) : 0.0f;
    float fz0 = track_touch_move ? nga_read_f32(ball + 0x100u) : 0.0f;
    float vy0 = track_jump ? nga_read_f32(ball + 0x3Cu) : 0.0f;
    float fy0 = track_jump ? nga_read_f32(ball + 0xFCu) : 0.0f;
    if ((nga_cheat_speed_mult > 10 || nga_cheat_jump_mult > 10 || (nga_touch_moving && nga_touch_mag < 0.98f)) &&
        ball >= HEAP_BASE && ball < HEAP_BASE + HEAP_SIZE) {
        float smult = (float)nga_cheat_speed_mult * 0.1f;
        if (nga_touch_moving && nga_touch_mag > 0.0f && nga_touch_mag < 1.0f) {
            float analog_s = 0.22f + 0.78f * nga_touch_mag;
            smult *= analog_s;
        }
        float jmult = (float)nga_cheat_jump_mult * 0.1f;
        float max_mult = (jmult > smult) ? jmult : smult;
        orig_15c = guest_read32(ball + 0x15Cu);
        orig_1e8 = guest_read32(ball + 0x1E8u);
        float v15c, v1e8;
        memcpy(&v15c, &orig_15c, 4);
        memcpy(&v1e8, &orig_1e8, 4);
        v15c *= smult;
        v1e8 *= max_mult;
        uint32_t n15c, n1e8;
        memcpy(&n15c, &v15c, 4);
        memcpy(&n1e8, &v1e8, 4);
        guest_write32(ball + 0x15Cu, n15c);
        guest_write32(ball + 0x1E8u, n1e8);
        scaled = 1;
    }
    nga_in_speed_cap_hook = 1;
    uint32_t ret = hle_call_guest4_ret(ctx, orig_fn, a0, a1, a2, a3);
    nga_in_speed_cap_hook = 0;
    if (track_touch_move) {
        /* Redirect the camera-forward force computed by Game::vfunc_3 along the true
           2D analog touch drag vector (nga_touch_ax right, nga_touch_ay forward)
           without rotating the camera! Enforce the true directional speed cap here:
           Game::vfunc_3 only caps velocity when dot(vel, +cam_fwd) >= 0, so moving
           backward or sideways otherwise bypassed the speed cap completely. */
        float fx1 = nga_read_f32(ball + 0xF8u);
        float fz1 = nga_read_f32(ball + 0x100u);
        float dfx = fx1 - fx0, dfz = fz1 - fz0;
        float fmag = sqrtf(dfx * dfx + dfz * dfz);
        if (fmag > 1.0f) {
            float fwd_x = dfx / fmag, fwd_z = dfz / fmag;
            float rx = -gles_cam_R_flt[0], rz = -gles_cam_R_flt[2];
            float rlen = sqrtf(rx * rx + rz * rz);
            if (rlen > 0.001f) { rx /= rlen; rz /= rlen; }
            else { rx = fwd_z; rz = -fwd_x; }
            float dir_x = nga_touch_ay * fwd_x + nga_touch_ax * rx;
            float dir_z = nga_touch_ay * fwd_z + nga_touch_ax * rz;
            float dlen = sqrtf(dir_x * dir_x + dir_z * dir_z);
            float ndx = (dlen > 0.001f) ? (dir_x / dlen) : fwd_x;
            float ndz = (dlen > 0.001f) ? (dir_z / dlen) : fwd_z;
            /* Match original Game::vfunc_3 backward speed cap (0.5x max_speed when
               pulling straight back, smoothly interpolated from 1.0x sideways). */
            float back_cap = (nga_touch_ay < 0.0f) ? (1.0f + 0.5f * nga_touch_ay) : 1.0f;
            float eff_max = nga_read_f32(ball + 0x15Cu) * back_cap;
            float rvx = nga_read_f32(ball + 0x38u) - nga_read_f32(ball + 0x124u);
            float rvz = nga_read_f32(ball + 0x40u) - nga_read_f32(ball + 0x12Cu);
            float v_along = rvx * ndx + rvz * ndz;
            float v_horiz = sqrtf(rvx * rvx + rvz * rvz);
            if (v_along > 0.0f && v_horiz >= eff_max) {
                nga_write_f32(ball + 0xF8u, fx0);
                nga_write_f32(ball + 0x100u, fz0);
            } else {
                float back_f = (nga_touch_ay < 0.0f) ? (1.0f + 0.35f * nga_touch_ay) : 1.0f;
                float new_dfx = fmag * back_f * dir_x;
                float new_dfz = fmag * back_f * dir_z;
                nga_write_f32(ball + 0xF8u, fx0 + new_dfx);
                nga_write_f32(ball + 0x100u, fz0 + new_dfz);
            }
        }
    }
    if (track_jump) {
        float jmult = (float)nga_cheat_jump_mult * 0.1f;
        float fy1 = nga_read_f32(ball + 0xFCu);
        float vy1 = nga_read_f32(ball + 0x3Cu);
        if (fy1 - fy0 > 100.0f) {
            nga_write_f32(ball + 0xFCu, fy0 + (fy1 - fy0) * jmult);
        }
        if (vy1 - vy0 > 50.0f) {
            nga_write_f32(ball + 0x3Cu, vy0 + (vy1 - vy0) * jmult);
        }
    }
    if (scaled) {
        guest_write32(ball + 0x15Cu, orig_15c);
        guest_write32(ball + 0x1E8u, orig_1e8);
    }
    ctx->r[0] = ret;
    hle_ret_lr(ctx);
}
static int gles_is_nr_tri_fn(uint32_t addr) {
    switch (addr) {
    case 0x11082B24u: case 0x11081754u: case 0x11080720u: case 0x1107F880u:
    case 0x1107EB28u: case 0x1107DF6Cu: case 0x1107CDF4u: case 0x1107BE60u:
    case 0x1107B2E4u: case 0x1107A948u: case 0x1107A084u: case 0x110796ACu:
        return 1;
    default:
        return 0;
    }
}
static void dump_gles_screen_png(SDL_Window *win, const char *path) {
#ifdef NGA_FBDEV
    (void)win; (void)path;
    return;
#else
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    if (ww <= 0 || wh <= 0) return;
    uint8_t *pix = malloc((size_t)ww * (size_t)wh * 4u);
    if (!pix) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, ww, wh, GL_RGBA, GL_UNSIGNED_BYTE, pix);

    FILE *f = fopen(path, "wb");
    if (!f) { free(pix); return; }
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    fwrite(sig, 1, 8, f);
    uint32_t w = (uint32_t)ww, h = (uint32_t)wh;
    uint8_t ihdr[13] = {
        (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
        (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h,
        8, 2, 0, 0, 0
    };
    fb_chunk(f, "IHDR", ihdr, 13);
    size_t stride = (size_t)w * 3u + 1u;
    size_t raw = stride * (size_t)h;
    size_t nblocks = (raw + 65535 - 1) / 65535;
    size_t zlen = 2 + nblocks * 5 + raw + 4;
    uint8_t *rawbuf = malloc(raw);
    uint8_t *z = malloc(zlen);
    if (!rawbuf || !z) { free(rawbuf); free(z); free(pix); fclose(f); return; }
    for (uint32_t y = 0; y < h; y++) {
        uint32_t sy = h - 1u - y;
        rawbuf[y * stride] = 0;
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t *p = &pix[(sy * w + x) * 4u];
            rawbuf[y * stride + 1 + x * 3 + 0] = p[0];
            rawbuf[y * stride + 1 + x * 3 + 1] = p[1];
            rawbuf[y * stride + 1 + x * 3 + 2] = p[2];
        }
    }
    z[0] = 0x78; z[1] = 0x01;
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
            s1 = (s1 + b) % 65521u;
            s2 = (s2 + s1) % 65521u;
        }
        done += take;
    }
    uint32_t adler = (s2 << 16) | s1;
    z[at++] = (uint8_t)(adler >> 24); z[at++] = (uint8_t)(adler >> 16);
    z[at++] = (uint8_t)(adler >> 8); z[at++] = (uint8_t)adler;
    fb_chunk(f, "IDAT", z, at);
    fb_chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(rawbuf); free(z); free(pix);
    fprintf(stderr, "gles dump: %s (%ux%u)\n", path, w, h);
#endif
}
/* Called at 2D-blit completion (quiescent buffer). Presents to the SDL
   window when due and optionally dumps the frame sequence for verification
   (HLE_BLITDUMP=N dumps every Nth completed blit). Presenting here instead
   of on a wall-clock timer avoids tearing the window mid-blit. */
static unsigned nga_blits;
static void nga_present(Context *ctx);
static void nga_ensure_window(void);
void nga_frame_boundary(Context *ctx) {
    nga_blits++; nga_dirty = 1;
    const char *bd = getenv("HLE_BLITDUMP");
    if (bd) {
        unsigned step = (unsigned)atoi(bd);
        if (step && (nga_blits % step) == 0 && hle_framebuffer) {
            char path[64];
            nga_mkdir_one("tmp/fb-seq");
            snprintf(path, sizeof(path), "tmp/fb-seq/fb-blit-%05u.png", nga_blits);
            dump_framebuffer_png_to(ctx, path);
        }
    }
    /* Present moved to app-tick entry (complete frame). Here only pump
       window events so close/input stay responsive between ticks. */
    nga_ensure_window();
}

static void nga_write_render_dims(uint32_t rc) {
    if (!rc || rc < 0x20000000u || rc >= 0x30000000u) return;
    guest_write32(rc + 0x30u, nga_fb_w);
    guest_write32(rc + 0x34u, nga_fb_h);
    guest_write32(rc + 0xECu, 0u);
    guest_write32(rc + 0xF0u, 0u);
    guest_write32(rc + 0xF4u, nga_fb_w);
    guest_write32(rc + 0xF8u, nga_fb_h);
    guest_write32(rc + 0xFCu, nga_fb_w);
    guest_write32(rc + 0x100u, nga_fb_h);
}

static void nga_menu_reposition_item(uint32_t it, int32_t old_w, int32_t old_h, int32_t new_w, int32_t new_h) {
    if (it < HEAP_BASE || it >= HEAP_BASE + HEAP_SIZE - 0x90u) return;
    int32_t va = (int32_t)guest_read32(it + 0x08u);
    int32_t ha = (int32_t)guest_read32(it + 0x0Cu);
    int32_t x  = (int32_t)guest_read32(it + 0x20u);
    int32_t y  = (int32_t)guest_read32(it + 0x24u);
    if (ha == 1)      x = (new_w / 2) + (x - old_w / 2);
    else if (ha == 2) x = new_w - (old_w - x);
    if (va == 1)      y = (new_h / 2) + (y - old_h / 2);
    else if (va == 2) y = new_h - (old_h - y);
    guest_write32(it + 0x20u, (uint32_t)x);
    guest_write32(it + 0x24u, (uint32_t)y);
}

static void nga_menu_relayout_page(uint32_t pg, uint32_t new_w, uint32_t new_h) {
    if (pg < HEAP_BASE || pg >= HEAP_BASE + HEAP_SIZE - 0xA4u) return;
    int32_t old_w = (int32_t)guest_read32(pg + 0x30u);
    int32_t old_h = (int32_t)guest_read32(pg + 0x34u);
    if (old_w < 100 || old_h < 100 || old_w > 2048 || old_h > 2048) return;
    if (old_w == (int32_t)new_w && old_h == (int32_t)new_h) return;
    int32_t nw = (int32_t)new_w, nh = (int32_t)new_h;
    static const uint32_t arr_offs[3] = { 0x38u, 0x44u, 0x50u }; /* decos/logo, items, softkeys */
    for (int a = 0; a < 3; a++) {
        uint32_t arr = guest_read32(pg + arr_offs[a]);
        uint32_t cnt = guest_read32(pg + arr_offs[a] + 4u);
        if (arr < HEAP_BASE || arr >= HEAP_BASE + HEAP_SIZE || cnt == 0u || cnt > 64u) continue;
        for (uint32_t i = 0; i < cnt; i++) {
            uint32_t it = guest_read32(arr + i * 4u);
            nga_menu_reposition_item(it, old_w, old_h, nw, nh);
        }
    }
    int32_t r20 = (int32_t)guest_read32(pg + 0x20u);
    int32_t r24 = (int32_t)guest_read32(pg + 0x24u);
    int32_t r2c = (int32_t)guest_read32(pg + 0x2Cu);
    guest_write32(pg + 0x20u, (uint32_t)(nw - (old_w - r20)));
    guest_write32(pg + 0x24u, (uint32_t)(nh - (old_h - r24)));
    guest_write32(pg + 0x2Cu, (uint32_t)(nh - (old_h - r2c)));
    guest_write32(pg + 0x30u, new_w);
    guest_write32(pg + 0x34u, new_h);
}

static void nga_menu_relayout_all(uint32_t menu, uint32_t new_w, uint32_t new_h) {
    if (menu < HEAP_BASE || menu >= HEAP_BASE + HEAP_SIZE - 0x90u) return;
    uint32_t pages = guest_read32(menu + 0x74u);
    if (pages >= HEAP_BASE && pages < HEAP_BASE + HEAP_SIZE - 23u * 4u) {
        for (uint32_t pi = 0; pi < 23u; pi++) {
            uint32_t pg = guest_read32(pages + pi * 4u);
            if (pg >= HEAP_BASE && pg < HEAP_BASE + HEAP_SIZE - 0xA4u) {
                nga_menu_relayout_page(pg, new_w, new_h);
            }
        }
    }
    uint32_t cur = guest_read32(menu + 0x80u);
    if (cur >= HEAP_BASE && cur < HEAP_BASE + HEAP_SIZE - 0xA4u) {
        nga_menu_relayout_page(cur, new_w, new_h);
    }
}

static void nga_sync_window_size(void) {
    if (!nga_window || nga_window_failed) return;
    int ww = 480, wh = 640;
    SDL_GetWindowSizeInPixels(nga_window, &ww, &wh);
    if (ww < 64) ww = 64;
    if (wh < 64) wh = 64;

    uint32_t lw, lh;
    if (ww >= wh) {
        lh = 240u;
        lw = (uint32_t)((240.0 * (double)ww / (double)wh) + 0.5);
    } else {
        lw = 240u;
        lh = (uint32_t)((240.0 * (double)wh / (double)ww) + 0.5);
    }
    lw = (lw + 1u) & ~1u;
    lh = (lh + 1u) & ~1u;
    if (lw < 160u) lw = 160u;
    if (lw > NGA_MAX_FB_W) lw = NGA_MAX_FB_W;
    if (lh < 160u) lh = 160u;
    if (lh > NGA_MAX_FB_H) lh = NGA_MAX_FB_H;

    if (lw != nga_fb_w || lh != nga_fb_h) {
        nga_fb_w = lw;
        nga_fb_h = lh;
        if (hle_display_info) {
            guest_write32(hle_display_info + 4, nga_fb_w);
            guest_write32(hle_display_info + 8, nga_fb_h);
        }
        nga_write_render_dims(nga_render_ctx);
        if (nga_active_menu) nga_menu_relayout_all(nga_active_menu, nga_fb_w, nga_fb_h);
    }
    if (nga_fb_w > 0u && nga_fb_h > 0u) {
        float asp = (float)nga_fb_w / (float)nga_fb_h;
        if (asp > 0.755f) {
            float tan_h_orig = 1.111111f * asp;
            float tan_h = tan_h_orig * sqrtf(0.75f / asp);
            if (tan_h > 1.28f) tan_h = 1.28f;
            float sc = tan_h_orig / tan_h;
            if (sc < 1.0f) sc = 1.0f;
            if (sc > 2.5f) sc = 2.5f;
            nga_cam_dist_scale = sc;
        } else {
            nga_cam_dist_scale = 1.0f;
        }
    }
    if (gles_ready) gles_update_fbo_for_window(nga_window, nga_fb_w, nga_fb_h);
}

static void nga_prefer_discrete_gpu(void) {
#if defined(_WIN32) || defined(__vita__)
    return;
#else
    const char *dgpu = getenv("NGA_DGPU");
    if (dgpu && dgpu[0] == '0') return;
    if (getenv("__NV_PRIME_RENDER_OFFLOAD") || getenv("DRI_PRIME")) return;
    if (access("/dev/nvidiactl", F_OK) == 0 &&
        (access("/usr/share/glvnd/egl_vendor.d/10_nvidia.json", F_OK) == 0 ||
         access("/usr/share/glvnd/egl_vendor.d/10_nvidia_wayland.json", F_OK) == 0)) {
        setenv("__NV_PRIME_RENDER_OFFLOAD", "1", 0);
        setenv("__GLX_VENDOR_LIBRARY_NAME", "nvidia", 0);
        setenv("__VK_LAYER_NV_optimus", "NVIDIA_only", 0);
        nga_logf("gpu: auto-enabled NVIDIA PRIME offload (set NGA_DGPU=0 to disable)");
    } else if (access("/dev/dri/renderD129", F_OK) == 0) {
        setenv("DRI_PRIME", "1", 0);
        nga_logf("gpu: auto-enabled DRI_PRIME=1 for secondary GPU (set NGA_DGPU=0 to disable)");
    }
#endif
}

int nga_lang_ru = 1;
static int nga_port_settings_path(char *out, size_t out_cap) {
    const char *dis = getenv("NGA_SAVE_DISABLE");
    if (dis && dis[0] && dis[0] != '0') return 0;
    char dir[3072];
    const char *env_dir = getenv("NGA_SAVE_DIR");
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    const char *appdata = getenv("APPDATA");
    if (env_dir && env_dir[0]) {
        snprintf(dir, sizeof(dir), "%s", env_dir);
    } else if (xdg && xdg[0]) {
        snprintf(dir, sizeof(dir), "%s/bounce-boing-voyage/saves", xdg);
    } else if (home && home[0]) {
        snprintf(dir, sizeof(dir), "%s/.local/share/bounce-boing-voyage/saves", home);
    } else if (appdata && appdata[0]) {
        snprintf(dir, sizeof(dir), "%s/BounceBoingTouchVoyage/saves", appdata);
    } else {
        snprintf(dir, sizeof(dir), "saves");
    }
    if (nga_mkdirs(dir) != 0) return 0;
    snprintf(out, out_cap, "%s/port_settings.cfg", dir);
    return 1;
}

static void nga_fast_cache_flush(void);

static void nga_port_settings_load(void) {
    static int loaded = 0;
    if (loaded) return;
    loaded = 1;
    char path[4096];
    if (!nga_port_settings_path(path, sizeof(path))) return;
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char key[64];
        int val = 0;
        if (sscanf(line, "%63[^=]=%d", key, &val) != 2) continue;
        if (!strcmp(key, "gfx_mode") && val >= 0 && val <= 2) nga_gfx_mode = val;
        else if (!strcmp(key, "gles_enabled")) gles_enabled = val ? 1 : 0;
        else if (!strcmp(key, "gles_res_preset") && val >= 0 && val <= 3) gles_res_preset = val;
        else if (!strcmp(key, "gles_persp_fix")) gles_persp_fix = val ? 1 : 0;
        else if (!strcmp(key, "gles_tex_linear")) { gles_tex_linear = val ? 1 : 0; nga_filter_linear = gles_tex_linear; }
        else if (!strcmp(key, "win_scale") && val >= 2 && val <= 4) nga_win_scale = val;
        else if (!strcmp(key, "fullscreen")) nga_fullscreen = val ? 1 : 0;
        else if (!strcmp(key, "keep_cam_dist")) nga_keep_cam_dist = val ? 1 : 0;
        else if (!strcmp(key, "fps_mode") && val >= 0 && val <= 4) nga_fps_mode = val;
        else if (!strcmp(key, "audio_muted")) nga_audio_muted = val ? 1 : 0;
        else if (!strcmp(key, "lang")) nga_lang_ru = val ? 1 : 0;
        else if (!strcmp(key, "cheat_all_levels")) nga_cheat_all_levels = val ? 1 : 0;
        else if (!strcmp(key, "cheat_inf_health")) nga_cheat_inf_health = val ? 1 : 0;
        else if (!strcmp(key, "cheat_speed_mult") && val >= 10 && val <= 50) nga_cheat_speed_mult = val;
        else if (!strcmp(key, "cheat_jump_mult") && val >= 10 && val <= 50) nga_cheat_jump_mult = val;
        else if (!strcmp(key, "touch_mode") && val >= 0 && val <= 2) nga_touch_mode = val;
        else if (!strcmp(key, "gyro_lr_deg") && val >= 20 && val <= 250) nga_gyro_lr_deg = val;
        else if (!strcmp(key, "gyro_fb_deg") && val >= 30 && val <= 250) nga_gyro_fb_deg = val;
        else if (!strcmp(key, "gyro_move_dz") && val >= 0 && val <= 40) nga_gyro_move_dz = val;
        else if (!strcmp(key, "gyro_turn_min") && val >= 0 && val <= 100) nga_gyro_turn_min = val;
        else if (!strcmp(key, "gyro_turn_max") && val >= 0 && val <= 100) nga_gyro_turn_max = val;
        else if (!strcmp(key, "gyro_turn_dz") && val >= 0 && val <= 70) nga_gyro_turn_dz = val;
        else if (!strcmp(key, "gyro_smooth") && val >= 10 && val <= 100) nga_gyro_smooth = val;
        else if (!strcmp(key, "touch_mode_chosen")) nga_touch_mode_chosen = val ? 1 : 0;
        else if (!strncmp(key, "kb_bind_", 8) && key[8] >= '0' && key[8] <= '5' && val > 0 && val < SDL_SCANCODE_COUNT) {
            nga_kb_bind[key[8] - '0'] = val;
        } else if (!strncmp(key, "gp_bind_", 8) && key[8] >= '0' && key[8] <= '5' && val >= 0 && val < SDL_GAMEPAD_BUTTON_COUNT) {
            nga_gp_bind[key[8] - '0'] = val;
        }
    }
    fclose(fp);
    /* Ensure MODERN / ORIGINAL presets always enforce their matching defaults on boot. */
    if (nga_gfx_mode == 0) {
        gles_enabled = 1;
        gles_res_preset = 3;
        gles_persp_fix = 1;
        gles_tex_linear = 1;
        nga_filter_linear = 1;
        nga_keep_cam_dist = 1;
        nga_fps_mode = 0;
    } else if (nga_gfx_mode == 1) {
        gles_enabled = 1;
        gles_res_preset = 0;
        gles_persp_fix = 0;
        gles_tex_linear = 0;
        nga_filter_linear = 0;
        nga_keep_cam_dist = 1;
        nga_fps_mode = 0;
    }
    nga_logf("port_settings: loaded \"%s\"", path);
}

static void nga_port_settings_save(void) {
    char path[4096], tmp[4120];
    if (!nga_port_settings_path(path, sizeof(path))) return;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fp = fopen(tmp, "w");
    if (!fp) return;
    fprintf(fp,
            "gfx_mode=%d\n"
            "gles_enabled=%d\n"
            "gles_res_preset=%d\n"
            "gles_persp_fix=%d\n"
            "gles_tex_linear=%d\n"
            "win_scale=%d\n"
            "fullscreen=%d\n"
            "keep_cam_dist=%d\n"
            "fps_mode=%d\n"
            "audio_muted=%d\n"
            "lang=%d\n"
            "cheat_all_levels=%d\n"
            "cheat_inf_health=%d\n"
            "cheat_speed_mult=%d\n"
            "cheat_jump_mult=%d\n"
            "touch_mode=%d\n"
            "gyro_lr_deg=%d\n"
            "gyro_fb_deg=%d\n"
            "gyro_move_dz=%d\n"
            "gyro_turn_min=%d\n"
            "gyro_turn_max=%d\n"
            "gyro_turn_dz=%d\n"
            "gyro_smooth=%d\n"
            "touch_mode_chosen=%d\n",
            nga_gfx_mode,
            gles_enabled, gles_res_preset, gles_persp_fix, gles_tex_linear,
            nga_win_scale, nga_fullscreen, nga_keep_cam_dist, nga_fps_mode, nga_audio_muted, nga_lang_ru,
            nga_cheat_all_levels, nga_cheat_inf_health, nga_cheat_speed_mult, nga_cheat_jump_mult,
            nga_touch_mode,
            nga_gyro_lr_deg, nga_gyro_fb_deg, nga_gyro_move_dz,
            nga_gyro_turn_min, nga_gyro_turn_max, nga_gyro_turn_dz, nga_gyro_smooth,
            nga_touch_mode_chosen);
    for (int i = 0; i < 6; i++) {
        fprintf(fp, "kb_bind_%d=%d\ngp_bind_%d=%d\n", i, nga_kb_bind[i], i, nga_gp_bind[i]);
    }
    int ok = (fflush(fp) == 0);
    if (fclose(fp) != 0) ok = 0;
    if (ok && nga_replace_file(tmp, path) == 0) {
        nga_logf("port_settings: saved \"%s\"", path);
    } else {
        remove(tmp);
    }
}

static void nga_ensure_window(void) {
    const char *env = getenv("NGA_WINDOW");
    const char *hg = getenv("NGA_HEADLESS_GLES");
    int want_win = (env && env[0] && env[0] != '0');
    int want_hidden = (hg && hg[0] && hg[0] != '0');
    if (!want_win && !want_hidden) return;
    if (!nga_window && !nga_window_failed) {
        nga_port_settings_load();
#ifndef __ANDROID__
        nga_prefer_discrete_gpu();
#endif
#ifdef __ANDROID__
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_SENSOR)) { fprintf(stderr, "sdl: init failed (%s), continuing headless\n", SDL_GetError()); nga_window_failed = 1; return; }
        {
            int scnt = 0;
            SDL_SensorID *sids = SDL_GetSensors(&scnt);
            if (sids) {
                for (int i = 0; i < scnt && !nga_accel_sensor; i++) {
                    if (SDL_GetSensorTypeForID(sids[i]) == SDL_SENSOR_ACCEL) {
                        nga_accel_sensor = SDL_OpenSensor(sids[i]);
                    }
                }
                SDL_free(sids);
            }
        }
#else
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) { fprintf(stderr, "sdl: init failed (%s), continuing headless\n", SDL_GetError()); nga_window_failed = 1; return; }
#endif
        {
            int gcnt = 0;
            SDL_JoystickID *gids = SDL_GetGamepads(&gcnt);
            if (gids) {
                for (int i = 0; i < gcnt && !nga_gamepad; i++) {
                    nga_gamepad = SDL_OpenGamepad(gids[i]);
                    if (nga_gamepad) {
                        fprintf(stderr, "sdl: gamepad connected: %s\n", SDL_GetGamepadName(nga_gamepad));
                    }
                }
                SDL_free(gids);
            }
        }
#ifdef _WIN32
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#endif
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        int init_w = 240 * nga_win_scale, init_h = 320 * nga_win_scale;
        const char *ew = getenv("NGA_WIN_W"), *eh = getenv("NGA_WIN_H");
        if (ew && atoi(ew) >= 160) init_w = atoi(ew);
        if (eh && atoi(eh) >= 160) init_h = atoi(eh);
#ifdef __ANDROID__
        nga_fullscreen = 1;
        SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN;
#else
        SDL_WindowFlags flags = SDL_WINDOW_OPENGL | (want_hidden ? SDL_WINDOW_HIDDEN : SDL_WINDOW_RESIZABLE);
#endif
        nga_window = SDL_CreateWindow("Bounce Boing Touch Voyage (OpenGL ES)", init_w, init_h, flags);
        if (!nga_window) { fprintf(stderr, "sdl: window failed (%s), continuing headless\n", SDL_GetError()); nga_window_failed = 1; return; }
#if !defined(__ANDROID__) && !defined(NGA_FBDEV) && !defined(__vita__)
        {
            SDL_Surface *icon_surf = SDL_CreateSurfaceFrom(
                NGA_APP_ICON_W, NGA_APP_ICON_H,
                SDL_PIXELFORMAT_RGBA32,
                (void *)nga_app_icon_rgba,
                NGA_APP_ICON_W * 4);
            if (icon_surf) {
                if (!SDL_SetWindowIcon(nga_window, icon_surf)) {
                    fprintf(stderr, "sdl: set window icon failed (%s)\n", SDL_GetError());
                }
                SDL_DestroySurface(icon_surf);
            }
        }
#endif
        if (nga_fullscreen && !want_hidden) {
            SDL_SetWindowFullscreen(nga_window, true);
            SDL_SyncWindow(nga_window);
        }
        nga_sync_window_size();
        if (!gles_init_gl(nga_window, nga_fb_w, nga_fb_h)) {
#ifdef __vita__
            nga_logf("FluxGL initialization failed");
            vita_error("Ошибка запуска графики. Проверьте libshacccg.suprx.");
            exit(1);
#else
            fprintf(stderr, "gles: init failed, continuing headless\n");
            nga_window_failed = 1;
            return;
#endif
        }
        nga_logf("gles: vendor=\"%s\" renderer=\"%s\" fbo=%ux%u",
                 gles_vendor_name, gles_renderer_name, gles_fbo_w, gles_fbo_h);
        {
            char title[128];
            snprintf(title, sizeof(title), "Bounce Boing Touch Voyage [%s]", gles_renderer_short);
            SDL_SetWindowTitle(nga_window, title);
        }
        const char *ef = getenv("NGA_FPS");
        if (ef && ef[0]) {
            if (!strcmp(ef, "60") || !strcmp(ef, "1")) nga_fps_mode = 1;
            else if (!strcmp(ef, "120") || !strcmp(ef, "2")) nga_fps_mode = 2;
            else if (!strcasecmp(ef, "vsync") || !strcmp(ef, "3")) nga_fps_mode = 3;
            else if (!strcasecmp(ef, "uncapped") || !strcasecmp(ef, "unlocked") || !strcmp(ef, "4")) nga_fps_mode = 4;
            else if (!strcmp(ef, "30") || !strcmp(ef, "0")) nga_fps_mode = 0;
        }
        SDL_GL_SetSwapInterval(nga_fps_mode == 3 ? 1 : 0);
        fprintf(stderr, "sdl: OpenGL ES 2.0 window open (Tab = settings, resize freely)\n");
    }
    if (nga_window_failed || !nga_window) return;
}

static uint32_t nga_scancode_to_ngi(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_W:
    case SDL_SCANCODE_UP:       return 0x00020000u; /* Up (0x37) */
    case SDL_SCANCODE_S:
    case SDL_SCANCODE_DOWN:     return 0x00040000u; /* Down (0x38) */
    case SDL_SCANCODE_A:
    case SDL_SCANCODE_LEFT:     return 0x00080000u; /* Left (0x35) */
    case SDL_SCANCODE_D:
    case SDL_SCANCODE_RIGHT:    return 0x00100000u; /* Right (0x36) */
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER: return 0x00010000u; /* D-pad Center / Enter (0x48) */
    case SDL_SCANCODE_SPACE:    return 0x01000000u; /* GameA / Jump / Action (0x50) */
    case SDL_SCANCODE_LSHIFT:
    case SDL_SCANCODE_RSHIFT:
    case SDL_SCANCODE_C:        return 0x02000000u; /* GameB (0x51) */
    case SDL_SCANCODE_Z:
    case SDL_SCANCODE_Q:        return 0x00001000u; /* LSK / Ok / Pause (0x46) */
    case SDL_SCANCODE_X:
    case SDL_SCANCODE_E:
    case SDL_SCANCODE_ESCAPE:
    case SDL_SCANCODE_BACKSPACE:return 0x00002000u; /* RSK / Back (0x47) */
    case SDL_SCANCODE_0:        return 0x00000200u;
    case SDL_SCANCODE_1: case SDL_SCANCODE_2: case SDL_SCANCODE_3:
    case SDL_SCANCODE_4: case SDL_SCANCODE_5: case SDL_SCANCODE_6:
    case SDL_SCANCODE_7: case SDL_SCANCODE_8: case SDL_SCANCODE_9:
        return 1u << (sc - SDL_SCANCODE_1);
    default: return 0;
    }
}

static uint32_t nga_top_scene(uint32_t *flow) {
    const uint32_t limit = HEAP_BASE + HEAP_SIZE;
    uint32_t app = guest_read32(0x00400058u);
    if (app < HEAP_BASE || app > limit - 0x274u) return 0;
    uint32_t gfm = guest_read32(app + 0x270u);
    if (gfm < HEAP_BASE || gfm > limit - 0x144u) return 0;
    uint32_t nsc = guest_read32(gfm + 0x128u);
    uint32_t sarr = guest_read32(gfm + 0x124u);
    if (!nsc || sarr < HEAP_BASE || sarr >= limit || nsc > (limit - sarr)/4u) return 0;
    uint32_t top = guest_read32(sarr + (nsc - 1u) * 4u);
    if (top < HEAP_BASE || top > limit - 0x84u) return 0;
    if (flow) *flow = gfm;
    return top;
}

/* Returns 1 when the active top scene is live 3D gameplay (GameScene),
   0 when a Menu, WorldMap, PopupScene, or Cutscene is on top. */
static int nga_in_gameplay(void) {
    uint32_t app = guest_read32(0x00400058u);
    if (app < HEAP_BASE || app >= HEAP_BASE + HEAP_SIZE) return 0;
    uint32_t gfm = guest_read32(app + 0x270u);
    if (gfm < HEAP_BASE || gfm >= HEAP_BASE + HEAP_SIZE) return 0;
    uint32_t nsc = guest_read32(gfm + 0x128u);
    uint32_t sarr = guest_read32(gfm + 0x124u);
    if (nsc == 0 || sarr < HEAP_BASE || sarr >= HEAP_BASE + HEAP_SIZE) return 0;
    uint32_t top = guest_read32(sarr + (nsc - 1u) * 4u);
    uint32_t game_sc = guest_read32(gfm + 0x13Cu);
    return (top != 0u && top == game_sc);
}

/* Returns 1 when the active top scene is WorldMap or
   LoadingScreenScene -- the two scenes whose BACKGROUND image is
   zoomed to fill landscape windows (backdrop quad/sprites only;
   3D scene and HUD keep normal scale). Vptr values are
   vtable_base+8 (first virtual-function slot; WorldMap ctor assigns
   &PTR_WorldMap__vfunc_0_000f0844, base 0xF083C). Both forms accepted
   defensively. (The PopupScene check in nga_enter_should_press_lsk
   compares against the base 0xEFDC8 only and is likewise off by 8.) */
static int nga_is_bg_zoom_scene(void) {
    uint32_t gfm;
    uint32_t top = nga_top_scene(&gfm);
    if (!top) return 0;
    uint32_t vt = guest_read32(top);
    if (vt == 0x000F0844u || vt == 0x000F083Cu ||   /* WorldMap */
        vt == 0x000F0460u || vt == 0x000F0458u)     /* LoadingScreenScene */
        return 1;
    uint32_t menu_sc = guest_read32(gfm + 0x140u);
    if (top == menu_sc && menu_sc >= HEAP_BASE && menu_sc < HEAP_BASE + HEAP_SIZE) {
        uint32_t cur_scr = guest_read32(menu_sc + 0x80u);
        if (cur_scr >= HEAP_BASE && cur_scr < HEAP_BASE + HEAP_SIZE - 0x90u) {
            uint32_t pid = guest_read32(cur_scr + 0x88u);
            /* 17=Level Complete (normal), 18=Level Complete (score), 21=Game Over */
            if (pid == 17u || pid == 18u || pid == 21u) return 2;
        }
    }
    return 0;
}

/* On softkey-only Menu screens (e.g. Level Complete, Game Over) or PopupScene
   tutorials where there are no selectable list items and a Left Softkey ("Ok")
   is present, map Enter / Gamepad A directly to LSK (0x00001000) so it confirms. */
static int nga_enter_should_press_lsk(void) {
    uint32_t app = guest_read32(0x00400058u);
    if (app < HEAP_BASE || app >= HEAP_BASE + HEAP_SIZE) return 0;
    uint32_t gfm = guest_read32(app + 0x270u);
    if (gfm < HEAP_BASE || gfm >= HEAP_BASE + HEAP_SIZE) return 0;
    uint32_t nsc = guest_read32(gfm + 0x128u);
    uint32_t sarr = guest_read32(gfm + 0x124u);
    if (nsc == 0 || sarr < HEAP_BASE || sarr >= HEAP_BASE + HEAP_SIZE) return 0;
    uint32_t top = guest_read32(sarr + (nsc - 1u) * 4u);
    if (!top) return 0;
    /* PopupScene (vtbl 0xEFDC8): always confirm with LSK ("Ok"). */
    if (top >= HEAP_BASE && top < HEAP_BASE + HEAP_SIZE && guest_read32(top) == 0x000EFDC8u) return 1;
    uint32_t menu_sc = guest_read32(gfm + 0x140u);
    if (top != menu_sc) return 0;
    uint32_t cur_scr = guest_read32(menu_sc + 0x80u);
    if (cur_scr < HEAP_BASE || cur_scr >= HEAP_BASE + HEAP_SIZE) return 0;
    if ((int32_t)guest_read32(cur_scr + 0x60u) != -1) return 0;
    uint32_t sk_arr = guest_read32(cur_scr + 0x50u);
    if (sk_arr < HEAP_BASE || sk_arr >= HEAP_BASE + HEAP_SIZE) return 0;
    return guest_read32(sk_arr) != 0u;
}

#ifdef __vita__
static uint32_t vita_held_keys;
#endif
#ifdef NGA_NGAGE
/* This cache fails in the guest material loader before a playable scene
   exists. Keep the map and save intact. Never redirect to another level. */
static uint64_t nga_map_notice_until;
static uint32_t nga_suppressed_keys;
static int nga_unsupported_map_node(Context *ctx) {
    uint32_t top = nga_top_scene(NULL);
    if (!top || !ng_has_bad_skybean02()) return 0;
    uint32_t vt = guest_read32(top);
    if (vt != 0x000F0844u && vt != 0x000F083Cu) return 0;
    uint32_t node = guest_read32(top + 0x48u);
    char name[64];
    if (node > HEAP_BASE + HEAP_SIZE - 0x50u ||
        !nga_bt_read_node_name(ctx, node, name, sizeof(name))) return 0;
#ifdef __vita__
    gles_memory_snapshot("map-confirm");
#endif
    if (strcmp(name, "D_skybean02")) return 0;
    nga_logf("WorldMap: refused skybean_level02.hgr (unsupported material), staying on map");
    nga_map_notice_until = nga_monotonic_ns() + 3500000000ull;
    return 1;
}
#endif

static void nga_send_key(Context *ctx, uint32_t ngi_key, int pressed) {
    if (!ngi_key || !hle_sys) return;
    if (host_read8(ctx, hle_sys + 0x19) == 0 || guest_read32(hle_sys + 0x20) == 0) return;
#ifdef NGA_NGAGE
    if (nga_suppressed_keys & ngi_key) {
        if (!pressed) nga_suppressed_keys &= ~ngi_key;
        return;
    }
    if (pressed && (ngi_key == 0x10000u || ngi_key == 0x1000u || ngi_key == 0x01000000u)
        && nga_unsupported_map_node(ctx)) {
        nga_suppressed_keys |= ngi_key;
        return;
    }
#endif
    uint32_t s1 = ctx->r[1], s2 = ctx->r[2], s3 = ctx->r[3], saved_sp = ctx->r[13];
    ctx->r[13] = saved_sp - 16u;
#ifdef __vita__
    if (pressed) vita_held_keys |= ngi_key;
    else vita_held_keys &= ~ngi_key;
#endif
    guest_write32(ctx->r[13], ngi_key);
    ctx->r[1] = 0; ctx->r[2] = 0; ctx->r[3] = 0;
    hle_call_guest(ctx, pressed ? 0x0005B768u : 0x0005B8D8u, hle_sys);
    ctx->r[1] = s1; ctx->r[2] = s2; ctx->r[3] = s3; ctx->r[13] = saved_sp;
}

static void nga_apply_filter(int linear) {
    gles_tex_linear = linear ? 1 : 0;
    nga_filter_linear = gles_tex_linear;
}

static void nga_apply_win_scale(int scale) {
    if (scale < 2) scale = 2;
    if (scale > 4) scale = 4;
    nga_win_scale = scale;
    if (nga_window) {
        SDL_SetWindowSize(nga_window, 240 * scale, 320 * scale);
        nga_sync_window_size();
    }
}

static void nga_apply_resolution(Context *ctx, int mode) {
    (void)ctx;
    if (mode < 0) mode = 0;
    if (mode > 3) mode = 3;
    gles_res_preset = mode;
    if (gles_ready && nga_window) gles_update_fbo_for_window(nga_window, nga_fb_w, nga_fb_h);
}

static const uint8_t *nga_glyph_5x7(char ch) {
    static const uint8_t sp[7] = {0,0,0,0,0,0,0};
    static const uint8_t g_0[7] = {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E};
    static const uint8_t g_1[7] = {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E};
    static const uint8_t g_2[7] = {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F};
    static const uint8_t g_3[7] = {0x1F,0x02,0x04,0x06,0x01,0x11,0x0E};
    static const uint8_t g_4[7] = {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02};
    static const uint8_t g_5[7] = {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E};
    static const uint8_t g_6[7] = {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E};
    static const uint8_t g_7[7] = {0x1F,0x01,0x02,0x04,0x08,0x08,0x08};
    static const uint8_t g_8[7] = {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E};
    static const uint8_t g_9[7] = {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C};
    static const uint8_t g_A[7] = {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11};
    static const uint8_t g_B[7] = {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E};
    static const uint8_t g_C[7] = {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E};
    static const uint8_t g_D[7] = {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E};
    static const uint8_t g_E[7] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F};
    static const uint8_t g_F[7] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10};
    static const uint8_t g_G[7] = {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F};
    static const uint8_t g_H[7] = {0x11,0x11,0x11,0x1F,0x11,0x11,0x11};
    static const uint8_t g_I[7] = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E};
    static const uint8_t g_J[7] = {0x07,0x02,0x02,0x02,0x12,0x12,0x0C};
    static const uint8_t g_K[7] = {0x11,0x12,0x14,0x18,0x14,0x12,0x11};
    static const uint8_t g_L[7] = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F};
    static const uint8_t g_M[7] = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11};
    static const uint8_t g_N[7] = {0x11,0x19,0x15,0x13,0x11,0x11,0x11};
    static const uint8_t g_O[7] = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E};
    static const uint8_t g_P[7] = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10};
    static const uint8_t g_Q[7] = {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D};
    static const uint8_t g_R[7] = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11};
    static const uint8_t g_S[7] = {0x0E,0x11,0x10,0x0E,0x01,0x11,0x0E};
    static const uint8_t g_T[7] = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04};
    static const uint8_t g_U[7] = {0x11,0x11,0x11,0x11,0x11,0x11,0x0E};
    static const uint8_t g_V[7] = {0x11,0x11,0x11,0x11,0x11,0x0A,0x04};
    static const uint8_t g_W[7] = {0x11,0x11,0x11,0x15,0x15,0x1B,0x11};
    static const uint8_t g_X[7] = {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11};
    static const uint8_t g_Y[7] = {0x11,0x11,0x0A,0x04,0x04,0x04,0x04};
    static const uint8_t g_Z[7] = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F};
    static const uint8_t g_col[7] = {0x00,0x04,0x04,0x00,0x04,0x04,0x00};
    static const uint8_t g_lp[7]  = {0x02,0x04,0x08,0x08,0x08,0x04,0x02};
    static const uint8_t g_rp[7]  = {0x08,0x04,0x02,0x02,0x02,0x04,0x08};
    static const uint8_t g_sl[7]  = {0x01,0x02,0x02,0x04,0x08,0x08,0x10};
    static const uint8_t g_gt[7]  = {0x10,0x08,0x04,0x02,0x04,0x08,0x10};
    static const uint8_t g_lt[7]  = {0x02,0x04,0x08,0x10,0x08,0x04,0x02};
    static const uint8_t g_min[7] = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00};
    static const uint8_t g_dot[7] = {0x00,0x00,0x00,0x00,0x00,0x04,0x04};
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    switch (ch) {
    case '0': return g_0; case '1': return g_1; case '2': return g_2; case '3': return g_3;
    case '4': return g_4; case '5': return g_5; case '6': return g_6; case '7': return g_7;
    case '8': return g_8; case '9': return g_9;
    case 'A': return g_A; case 'B': return g_B; case 'C': return g_C; case 'D': return g_D;
    case 'E': return g_E; case 'F': return g_F; case 'G': return g_G; case 'H': return g_H;
    case 'I': return g_I; case 'J': return g_J; case 'K': return g_K; case 'L': return g_L;
    case 'M': return g_M; case 'N': return g_N; case 'O': return g_O; case 'P': return g_P;
    case 'Q': return g_Q; case 'R': return g_R; case 'S': return g_S; case 'T': return g_T;
    case 'U': return g_U; case 'V': return g_V; case 'W': return g_W; case 'X': return g_X;
    case 'Y': return g_Y; case 'Z': return g_Z;
    case ':': return g_col; case '(': return g_lp; case ')': return g_rp;
    case '/': return g_sl; case '>': return g_gt; case '<': return g_lt;
    case '-': return g_min; case '.': return g_dot;
    default: return sp;
    }
}

#ifdef NGA_RU
#include "ru_ui.h"
#define NGA_LABEL(en, ru) (nga_lang_ru ? (ru) : (en))
#define NGA_CELLS(s) (nga_lang_ru ? ru_width(s) : strlen(s))
#else
#define NGA_LABEL(en, ru) en
#define NGA_CELLS(s) strlen(s)
#endif

static void nga_draw_text(float x, float y, float scale, const char *s, Uint8 r, Uint8 g, Uint8 b) {
    for (int i = 0; *s; i++) {
#ifdef NGA_RU
        const uint8_t *rows = ru_next_glyph(&s);
#else
        const uint8_t *rows = nga_glyph_5x7(*s++);
#endif
        for (int row = 0; row < 7; row++) {
            uint8_t bits = rows[row];
            for (int col = 0; col < 5;) {
                if (!(bits & (16u >> col))) { ++col; continue; }
                int first = col++;
                while (col < 5 && (bits & (16u >> col))) ++col;
                gles_ui_rect(x + (i * 6 + first) * scale, y + row * scale,
                             (col - first) * scale, scale, r, g, b, 255);
            }
        }
    }
}

static int nga_menu_row_count(void) {
    if (nga_menu_tab == 0) return 11;
    if (nga_menu_tab == 1) return 6;
#ifdef __ANDROID__
    if (nga_touch_mode == 2) return 11; /* tab + mode + 7 gyro sliders + recenter + resume */
    if (nga_touch_mode == 0) return 8;  /* tab + mode + 5 Bounce Touch Controls guide lines + resume */
    return 3; /* tab + mode + resume */
#else
    return 9; /* CONTROLS on Desktop: tab + 6 actions + reset + resume */
#endif
}

static void nga_menu_switch_tab(int new_tab) {
    new_tab = (new_tab + 3) % 3;
    nga_menu_rebind_idx = -1;
    if (new_tab != nga_menu_tab) {
        nga_menu_tab = new_tab;
        int n = nga_menu_row_count();
        if (nga_menu_cursor >= n) nga_menu_cursor = n - 1;
    }
}

static void nga_draw_overlay(void) {
    int rw = 480, rh = 640;
    SDL_GetWindowSizeInPixels(nga_window, &rw, &rh);
    gles_ui_begin(rw, rh);
    gles_ui_rect(0, 0, (float)rw, (float)rh, 0, 0, 0, 165);

    float s = fminf((float)rw / 240.0f, (float)rh / 292.0f);
    if (s < 1.5f) s = 1.5f;
    float pw = 228.0f * s, ph = 284.0f * s;
    float px = ((float)rw - pw) * 0.5f;
    float py = ((float)rh - ph) * 0.5f;

    /* Panel background + border */
    nga_ui_px = px; nga_ui_py = py; nga_ui_pw = pw; nga_ui_ph = ph;
    gles_ui_rect(px - s, py - s, pw + 2 * s, ph + 2 * s, 95, 165, 255, 255);
    gles_ui_rect(px, py, pw, ph, 20, 26, 38, 240);

    nga_draw_text(px + 10 * s, py + 9 * s, s * 1.12f, NGA_LABEL("PORT SETTINGS", "НАСТРОЙКИ ПОРТА"), 255, 220, 90);
    gles_ui_rect(px + 8 * s, py + 21 * s, pw - 16 * s, s, 70, 95, 135, 255);

    /* Tab bar (cursor == 0): 3 tabs GRAPHICS | CHEATS | CONTROLS */
    float ty = py + 26 * s;
    float tw = (pw - 24 * s) / 3.0f;
    nga_ui_tab_y = ty - 2 * s; nga_ui_tab_h = 18 * s; nga_ui_tab_w = tw;
    const char *tab_names[3] = { NGA_LABEL("GRAPHICS", "ГРАФИКА"),
        NGA_LABEL("CHEATS", "ЧИТЫ"), NGA_LABEL("CONTROLS", "УПРАВЛЕНИЕ") };
    if (nga_menu_cursor == 0) {
        gles_ui_rect(px + 6 * s, ty - 2 * s, pw - 12 * s, 18 * s, 55, 105, 185, 150);
    }
    for (int t = 0; t < 3; t++) {
        float tx = px + 8 * s + t * (tw + 4 * s);
        nga_ui_tab_x[t] = tx;
        int act = (nga_menu_tab == t);
        gles_ui_rect(tx, ty, tw, 14 * s,
            act ? 55 : 30, act ? 110 : 38, act ? 195 : 54, act ? 245 : 220);
        float text_w = (float)NGA_CELLS(tab_names[t]) * 6.0f * (s * 0.80f);
        nga_draw_text(tx + (tw - text_w) * 0.5f, ty + 4.0f * s, s * 0.80f, tab_names[t],
            act ? 255 : 155, act ? 235 : 170, act ? 110 : 190);
    }
    gles_ui_rect(px + 8 * s, ty + 17 * s, pw - 16 * s, s, 70, 95, 135, 255);

    char lines[10][96];
    int locked[10] = {0};
#ifdef NGA_RU
    int n_items = ru_menu_rows(lines, locked);
#else
    int n_items = 0;
    if (nga_menu_tab == 0) {
        static const char *mode_names[3] = { "MODERN", "ORIGINAL", "CUSTOM" };
        static const char *res_names[4] = { "ORIGINAL (240X320)", "50% (FAST)", "75% (BALANCED)", "NATIVE" };
        static const char *fps_names[5] = { "30 FPS (ORIG)", "60 FPS", "120 FPS", "VSYNC", "UNCAPPED" };
        int is_locked = (nga_gfx_mode != 2);
        snprintf(lines[0], sizeof(lines[0]), "MODE: %s", mode_names[nga_gfx_mode]);
        snprintf(lines[1], sizeof(lines[1]), "GPU: %s", gles_enabled ? "OPENGL ES 2.0" : "SOFTWARE CPU (ORIG)");
        snprintf(lines[2], sizeof(lines[2]), "3D RES: %s", res_names[(gles_res_preset >= 0 && gles_res_preset <= 3) ? gles_res_preset : 3]);
        snprintf(lines[3], sizeof(lines[3]), "3D SMOOTH: %s", gles_persp_fix ? "MODERN" : "ORIGINAL");
        snprintf(lines[4], sizeof(lines[4]), "FILTER: %s", gles_tex_linear ? "LINEAR" : "NEAREST");
#ifdef __vita__
        snprintf(lines[5], sizeof(lines[5]), "%s", nga_lang_ru ? "LANGUAGE: RUSSIAN" : "LANGUAGE: ENGLISH");
        locked[5] = 0;
#else
        snprintf(lines[5], sizeof(lines[5]), "FULLSCREEN: %s", nga_fullscreen ? "ON" : "OFF");
#endif
        snprintf(lines[6], sizeof(lines[6]), "KEEP CAM DIST: %s", nga_keep_cam_dist ? "ON" : "OFF");
        snprintf(lines[7], sizeof(lines[7]), "FPS: %s", fps_names[nga_fps_mode]);
        snprintf(lines[8], sizeof(lines[8]), "AUDIO: %s", nga_audio_muted ? "MUTED" : "ON");
        snprintf(lines[9], sizeof(lines[9]), "RESUME GAME");
        locked[1] = is_locked;
        locked[2] = is_locked;
        locked[3] = is_locked;
        locked[4] = is_locked;
        locked[6] = is_locked;
        locked[7] = is_locked;
        n_items = 10;
    } else if (nga_menu_tab == 1) {
        snprintf(lines[0], sizeof(lines[0]), "ALL LEVELS/FORMS: %s", nga_cheat_all_levels ? "ON" : "OFF");
        snprintf(lines[1], sizeof(lines[1]), "LOCK HEALTH: %s", nga_cheat_inf_health ? "ON" : "OFF");
        snprintf(lines[2], sizeof(lines[2]), "SPEED MULT: %d.%dX", nga_cheat_speed_mult / 10, nga_cheat_speed_mult % 10);
        snprintf(lines[3], sizeof(lines[3]), "JUMP MULT: %d.%dX", nga_cheat_jump_mult / 10, nga_cheat_jump_mult % 10);
        snprintf(lines[4], sizeof(lines[4]), "RESUME GAME");
        n_items = 5;
    } else {
#ifdef __ANDROID__
        static const char *tm_names[3] = { "BOUNCE TOUCH CONTROLS", "DUAL ANALOG", "GYRO TILT" };
        snprintf(lines[0], sizeof(lines[0]), "MODE: %s", tm_names[nga_touch_mode]);
        if (nga_touch_mode == 2) {
            snprintf(lines[1], sizeof(lines[1]), "L/R FULL: < %d.%d DEG >", nga_gyro_lr_deg / 10, nga_gyro_lr_deg % 10);
            snprintf(lines[2], sizeof(lines[2]), "F/B FULL: < %d.%d DEG >", nga_gyro_fb_deg / 10, nga_gyro_fb_deg % 10);
            snprintf(lines[3], sizeof(lines[3]), "MOVE DZ:  < %d%% >", nga_gyro_move_dz);
            snprintf(lines[4], sizeof(lines[4]), "CAM MIN:  < %d%% >", nga_gyro_turn_min);
            snprintf(lines[5], sizeof(lines[5]), "CAM MAX:  < %d%% >", nga_gyro_turn_max);
            snprintf(lines[6], sizeof(lines[6]), "CAM DZ:   < %d%% >", nga_gyro_turn_dz);
            snprintf(lines[7], sizeof(lines[7]), "SMOOTH:   < %d%% >", nga_gyro_smooth);
            snprintf(lines[8], sizeof(lines[8]), "RECENTER GYRO");
            snprintf(lines[9], sizeof(lines[9]), "RESUME GAME");
            n_items = 10;
        } else if (nga_touch_mode == 0) {
            snprintf(lines[1], sizeof(lines[1]), "MOVING");
            snprintf(lines[2], sizeof(lines[2]), "ROTATING");
            snprintf(lines[3], sizeof(lines[3]), "JUMPING");
            snprintf(lines[4], sizeof(lines[4]), "CHANGE FORM");
            snprintf(lines[5], sizeof(lines[5]), "PAUSE: PRESS BACK BUTTON");
            snprintf(lines[6], sizeof(lines[6]), "RESUME GAME");
            locked[1] = locked[2] = locked[3] = locked[4] = locked[5] = 1;
            n_items = 7;
        } else {
            snprintf(lines[1], sizeof(lines[1]), "RESUME GAME");
            n_items = 2;
        }
#else
        static const char *act_names[6] = { "UP", "DOWN", "LEFT", "RIGHT", "JUMP", "FORM" };
        for (int i = 0; i < 6; i++) {
            if (nga_menu_rebind_idx == i) {
                snprintf(lines[i], sizeof(lines[i]), "%s: PRESS KEY OR BTN...", act_names[i]);
            } else {
#ifdef __vita__
                snprintf(lines[i], sizeof(lines[i]), "%s: %s", act_names[i], nga_gp_btn_name(nga_gp_bind[i]));
#else
                const char *kn = SDL_GetScancodeName((SDL_Scancode)nga_kb_bind[i]);
                if (!kn || !kn[0]) kn = "?";
                snprintf(lines[i], sizeof(lines[i]), "%-5s: %-8.8s / GP:%s",
                         act_names[i], kn, nga_gp_btn_name(nga_gp_bind[i]));
#endif
            }
        }
        snprintf(lines[6], sizeof(lines[6]), "RESET DEFAULTS");
        snprintf(lines[7], sizeof(lines[7]), "RESUME GAME");
        n_items = 8;
#endif
    }

#endif
    float row_step = (n_items >= 10) ? 19.5f : ((nga_menu_tab == 2) ? 21.0f : 22.0f);
    nga_ui_row_count = n_items;
    nga_ui_row_h = 16.0f * s;
#ifdef __ANDROID__
    int is_bt_guide = (nga_menu_tab == 2 && nga_touch_mode == 0);
    static const char *bt_sub[4] = {
        "HOLD & DRAG SCREEN",
        "HOLD LEFT OR RIGHT EDGE OF SCREEN",
        "DOUBLE-TAP THE MIDDLE",
        "TAP WITH TWO FINGERS",
    };
#endif
    for (int i = 0; i < n_items; i++) {
        int row_idx = i + 1;
        float iy = py + (50.0f + i * row_step) * s;
#ifdef __ANDROID__
        if (is_bt_guide) {
            if (i == 0) iy = py + 50.0f * s;
            else if (i >= 1 && i <= 4) iy = py + (72.0f + (i - 1) * 34.0f) * s;
            else if (i == 5) iy = py + 210.0f * s;
            else iy = py + 226.0f * s;
        }
#endif
        nga_ui_row_y[i] = iy - 4.0f * s;
        if (row_idx == nga_menu_cursor) {
            int reb = (nga_menu_tab == 2 && nga_menu_rebind_idx == i);
            gles_ui_rect(px + 8 * s, iy - 3 * s, pw - 16 * s, 14 * s,
                reb ? 160 : (locked[i] ? 55 : 45),
                reb ? 110 : (locked[i] ? 60 : 90),
                reb ? 30  : (locked[i] ? 75 : 160), 220);
            nga_draw_text(px + 12 * s, iy, s, ">",
                locked[i] ? 150 : 255, locked[i] ? 155 : 230, locked[i] ? 165 : 100);
        }
        uint8_t cr = locked[i] ? 150 : (row_idx == nga_menu_cursor ? 255 : 210);
        uint8_t cg = locked[i] ? 185 : (row_idx == nga_menu_cursor ? 255 : 220);
        uint8_t cb = locked[i] ? 220 : (row_idx == nga_menu_cursor ? 255 : 230);
#ifdef __ANDROID__
        if (is_bt_guide && i >= 1 && i <= 4) {
            float tx = px + 66.0f * s;
            nga_draw_text(tx, iy + 2.0f * s, s * 0.88f, lines[i], 255, 225, 105);
            nga_draw_text(tx, iy + 14.0f * s, s * 0.72f, bt_sub[i - 1], 220, 238, 255);
        } else {
            nga_draw_text(px + 22 * s, iy, s * (nga_menu_tab == 2 ? 0.88f : 0.92f), lines[i], cr, cg, cb);
        }
#else
        nga_draw_text(px + 22 * s, iy, s * (nga_menu_tab == 2 ? 0.90f : 0.92f), lines[i], cr, cg, cb);
#endif
    }

    if (nga_menu_tab == 1) {
        nga_draw_text(px + 10 * s, py + ph - 38 * s, s * 0.68f, NGA_LABEL("ALL LEVELS DOES NOT OVERWRITE SAVE", "ОТКРЫТИЕ УРОВНЕЙ НЕ МЕНЯЕТ СОХРАНЕНИЕ"), 145, 225, 165);
    } else if (nga_menu_tab == 2) {
#ifdef __ANDROID__
        nga_draw_text(px + 10 * s, py + ph - 38 * s, s * 0.68f,
            nga_touch_mode == 2 ? "TAP LEFT (-) OR RIGHT (+) TO TUNE GYRO"
                                : "TAP MODE ROW TO SWITCH CONTROL STYLE",
            255, 230, 120);
#elif defined(NGA_RU)
        nga_draw_text(px + 10 * s, py + ph - 38 * s, s * 0.68f,
            nga_menu_rebind_idx >= 0 ? "ВЫБЕРИТЕ КНОПКУ. SELECT ДЛЯ ОТМЕНЫ" : "X НАЗНАЧИТЬ КНОПКУ",
            255, 230, 120);
#else
        nga_draw_text(px + 10 * s, py + ph - 38 * s, s * 0.68f,
            nga_menu_rebind_idx >= 0 ? "PRESS ANY KEY OR GAMEPAD BTN (ESC:CANCEL)"
                                     : "ENTER/A: REBIND KEY OR GAMEPAD BUTTON",
            255, 230, 120);
#endif
    }
    char dev_line[64];
#if defined(__vita__) && defined(NGA_RU)
    snprintf(dev_line, sizeof(dev_line), "%s", vita_vram_line);
#elif defined(NGA_RU)
    snprintf(dev_line, sizeof(dev_line), "PS VITA / %s", gles_enabled ? "FLUXGL" : "CPU");
#else
    snprintf(dev_line, sizeof(dev_line), "DEV: %s", gles_enabled ? gles_renderer_short : "SOFTWARE CPU (ORIG)");
#endif
    nga_draw_text(px + 10 * s, py + ph - 25 * s, s * 0.68f, dev_line, 130, 210, 255);
#ifdef __ANDROID__
    nga_draw_text(px + 10 * s, py + ph - 12 * s, s * 0.68f, "TAP TAB/ROW TO CHANGE  BACK:CLOSE", 150, 175, 205);
#elif defined(NGA_RU)
    nga_draw_text(px + 10 * s, py + ph - 12 * s, s * 0.68f, "КРЕСТОВИНА ВЫБОР   L/R ВКЛАДКИ   SELECT ВЫХОД", 150, 175, 205);
#elif defined(__vita__)
    nga_draw_text(px + 10 * s, py + ph - 12 * s, s * 0.68f, "D-PAD CHANGE  L/R TABS  SELECT CLOSE", 150, 175, 205);
#else
    nga_draw_text(px + 10 * s, py + ph - 12 * s, s * 0.68f, "ARROWS:CHANGE  Q/E:TAB  TAB:CLOSE", 150, 175, 205);
#endif
    gles_ui_flush();
#ifdef __ANDROID__
    if (is_bt_guide) {
        /* Draw large, crisp gesture reference icons next to Moving/Rotating/Jumping/Form rows */
        for (int i = 1; i <= 4; i++) {
            float iy = py + (72.0f + (i - 1) * 34.0f) * s;
            float ih = 30.0f * s;
            float iw = ih * (200.0f / 130.0f);
            gles_ui_draw_ctrl_icon(2 + i, px + 14.0f * s, iy - 3.0f * s, iw, ih, 1.0f);
        }
    }
#endif
}

static void nga_apply_gfx_mode(Context *ctx, int mode) {
    nga_gfx_mode = (mode + 3) % 3;
    if (nga_gfx_mode == 0) { /* MODERN */
        gles_enabled = 1;
        nga_apply_resolution(ctx, 3); /* NATIVE */
        gles_persp_fix = 1;
        nga_apply_filter(1); /* LINEAR */
        nga_keep_cam_dist = 1;
        nga_fps_mode = 3; /* VSYNC */
        nga_next_tick_ns = 0;
        if (gles_ready && nga_window) SDL_GL_SetSwapInterval(1);
    } else if (nga_gfx_mode == 1) { /* ORIGINAL */
        gles_enabled = 1;
        nga_apply_resolution(ctx, 0); /* ORIGINAL (240X320) */
        gles_persp_fix = 0;
        nga_apply_filter(0); /* NEAREST */
        nga_keep_cam_dist = 1;
        nga_fps_mode = 0; /* 30 FPS (ORIG) */
        nga_next_tick_ns = 0;
        if (gles_ready && nga_window) SDL_GL_SetSwapInterval(0);
    }
}

static void nga_menu_adjust(Context *ctx, int dir) {
    if (nga_menu_cursor == 0) {
        nga_menu_switch_tab(nga_menu_tab + dir);
        return;
    }
    int item = nga_menu_cursor - 1;
    int saved = 0;
    if (nga_menu_tab == 0) {
        int is_custom = (nga_gfx_mode == 2);
        switch (item) {
        case 0: nga_apply_gfx_mode(ctx, nga_gfx_mode + dir); nga_fast_cache_flush(); saved = 1; break;
        case 1: if (is_custom) { gles_enabled = !gles_enabled; nga_fast_cache_flush(); saved = 1; } break;
        case 2: if (is_custom) { nga_apply_resolution(ctx, (gles_res_preset + dir + 4) % 4); saved = 1; } break;
        case 3: if (is_custom) { gles_persp_fix = !gles_persp_fix; saved = 1; } break;
        case 4: if (is_custom) { nga_apply_filter(!gles_tex_linear); saved = 1; } break;
        case 5:
#ifdef __vita__
            break;
#endif
            nga_fullscreen = !nga_fullscreen;
            if (nga_window) {
                SDL_SetWindowFullscreen(nga_window, nga_fullscreen ? true : false);
                SDL_SyncWindow(nga_window);
                nga_sync_window_size();
            }
            saved = 1;
            break;
        case 6:
            if (is_custom) { nga_keep_cam_dist = !nga_keep_cam_dist; saved = 1; }
            break;
        case 7:
            if (is_custom) {
                nga_fps_mode = (nga_fps_mode + dir + 5) % 5;
                nga_next_tick_ns = 0;
                if (gles_ready && nga_window) SDL_GL_SetSwapInterval(nga_fps_mode == 3 ? 1 : 0);
                saved = 1;
            }
            break;
        case 8:
            nga_audio_muted = !nga_audio_muted;
            if (!nga_audio_muted && !nga_sdl_audio) nga_audio_ensure();
            if (nga_sdl_audio) {
                if (nga_audio_muted) SDL_PauseAudioStreamDevice(nga_sdl_audio);
                else if (nga_audio_playing) SDL_ResumeAudioStreamDevice(nga_sdl_audio);
            }
            saved = 1;
            break;
        case 9: nga_menu_open = 0; break;
        }
    } else if (nga_menu_tab == 1) {
        switch (item) {
        case 0:
            nga_cheat_all_levels = !nga_cheat_all_levels;
            saved = 1;
            break;
        case 1:
            nga_cheat_inf_health = !nga_cheat_inf_health;
            saved = 1;
            break;
        case 2:
            nga_cheat_speed_mult += dir * 5;
            if (nga_cheat_speed_mult < 10) nga_cheat_speed_mult = 50;
            if (nga_cheat_speed_mult > 50) nga_cheat_speed_mult = 10;
            saved = 1;
            break;
        case 3:
            nga_cheat_jump_mult += dir * 5;
            if (nga_cheat_jump_mult < 10) nga_cheat_jump_mult = 50;
            if (nga_cheat_jump_mult > 50) nga_cheat_jump_mult = 10;
            saved = 1;
            break;
        case 4:
            nga_menu_open = 0;
            break;
        }
    } else {
#ifdef __ANDROID__
        if (item == 0) {
            nga_touch_mode = (nga_touch_mode + dir + 3) % 3;
            nga_touch_mode_chosen = 1;
            nga_gyro_calibrated = 0;
            saved = 1;
        } else if (nga_touch_mode == 2) {
            switch (item) {
            case 1: /* L/R FULL DEG (2.0..25.0, step 0.5) */
                nga_gyro_lr_deg += dir * 5;
                if (nga_gyro_lr_deg < 20) nga_gyro_lr_deg = 20;
                if (nga_gyro_lr_deg > 250) nga_gyro_lr_deg = 250;
                saved = 1;
                break;
            case 2: /* F/B FULL DEG (3.0..25.0, step 0.5) */
                nga_gyro_fb_deg += dir * 5;
                if (nga_gyro_fb_deg < 30) nga_gyro_fb_deg = 30;
                if (nga_gyro_fb_deg > 250) nga_gyro_fb_deg = 250;
                saved = 1;
                break;
            case 3: /* MOVE DZ % (0..40, step 2) */
                nga_gyro_move_dz += dir * 2;
                if (nga_gyro_move_dz < 0) nga_gyro_move_dz = 0;
                if (nga_gyro_move_dz > 40) nga_gyro_move_dz = 40;
                saved = 1;
                break;
            case 4: /* CAM MIN % (0..100, step 5) */
                nga_gyro_turn_min += dir * 5;
                if (nga_gyro_turn_min < 0) nga_gyro_turn_min = 0;
                if (nga_gyro_turn_min > 100) nga_gyro_turn_min = 100;
                if (nga_gyro_turn_min > nga_gyro_turn_max) nga_gyro_turn_max = nga_gyro_turn_min;
                saved = 1;
                break;
            case 5: /* CAM MAX % (0..100, step 5) */
                nga_gyro_turn_max += dir * 5;
                if (nga_gyro_turn_max < 0) nga_gyro_turn_max = 0;
                if (nga_gyro_turn_max > 100) nga_gyro_turn_max = 100;
                if (nga_gyro_turn_max < nga_gyro_turn_min) nga_gyro_turn_min = nga_gyro_turn_max;
                saved = 1;
                break;
            case 6: /* CAM DZ % (0..70, step 5) */
                nga_gyro_turn_dz += dir * 5;
                if (nga_gyro_turn_dz < 0) nga_gyro_turn_dz = 0;
                if (nga_gyro_turn_dz > 70) nga_gyro_turn_dz = 70;
                saved = 1;
                break;
            case 7: /* SMOOTH % (10..100, step 5) */
                nga_gyro_smooth += dir * 5;
                if (nga_gyro_smooth < 10) nga_gyro_smooth = 10;
                if (nga_gyro_smooth > 100) nga_gyro_smooth = 100;
                saved = 1;
                break;
            case 8:
                nga_gyro_calibrated = 0;
                nga_menu_open = 0;
                break;
            case 9:
                nga_menu_open = 0;
                break;
            }
        } else if (nga_touch_mode == 0) {
            if (item == 6) nga_menu_open = 0;
        } else if (item == 1) {
            nga_menu_open = 0;
        }
#else
        if (item >= 0 && item < 6) {
            nga_menu_rebind_idx = item;
        } else if (item == 6) {
            nga_reset_default_binds();
            saved = 1;
        } else if (item == 7) {
            nga_menu_open = 0;
        }
#endif
    }
    if (saved) nga_port_settings_save();
    nga_logf("menu adjust: tab=%d cursor=%d all_lvl=%d inf_hp=%d spd=%d jmp=%d",
             nga_menu_tab, nga_menu_cursor, nga_cheat_all_levels, nga_cheat_inf_health,
             nga_cheat_speed_mult, nga_cheat_jump_mult);
}

static void nga_menu_handle_pointer(Context *ctx, float mx, float my) {
    if (nga_menu_rebind_idx >= 0) {
        nga_menu_rebind_idx = -1;
        return;
    }
    if (mx < nga_ui_px || mx > nga_ui_px + nga_ui_pw ||
        my < nga_ui_py || my > nga_ui_py + nga_ui_ph) {
        nga_menu_open = 0;
        return;
    }
    if (my >= nga_ui_tab_y && my <= nga_ui_tab_y + nga_ui_tab_h) {
        for (int t = 0; t < 3; t++) {
            if (mx >= nga_ui_tab_x[t] && mx <= nga_ui_tab_x[t] + nga_ui_tab_w) {
                nga_menu_switch_tab(t);
                nga_menu_cursor = 0;
                return;
            }
        }
        return;
    }
    for (int i = 0; i < nga_ui_row_count; i++) {
        if (my >= nga_ui_row_y[i] && my <= nga_ui_row_y[i] + nga_ui_row_h) {
            nga_menu_cursor = i + 1;
            int dir = (mx < nga_ui_px + nga_ui_pw * 0.45f) ? -1 : 1;
            nga_menu_adjust(ctx, dir);
            return;
        }
    }
}

static void nga_touch_pulse_key(Context *ctx, uint32_t bit, uint64_t dur_ms) {
    if (nga_touch_pulse_bit && nga_touch_pulse_bit != bit) {
        nga_send_key(ctx, nga_touch_pulse_bit, 0);
    }
    nga_touch_pulse_bit = bit;
    nga_touch_pulse_until_ns = nga_monotonic_ns() + dur_ms * 1000000ull;
    nga_send_key(ctx, bit, 1);
}

static uint32_t nga_get_game_mode(void) {
    uint32_t app = guest_read32(0x00400058u);
    if (app < HEAP_BASE || app >= HEAP_BASE + HEAP_SIZE) return 0u;
    uint32_t gfm = guest_read32(app + 0x270u);
    if (gfm < HEAP_BASE || gfm >= HEAP_BASE + HEAP_SIZE) return 0u;
    uint32_t game_sc = guest_read32(gfm + 0x13Cu);
    if (game_sc < HEAP_BASE || game_sc >= HEAP_BASE + HEAP_SIZE) return 0u;
    return guest_read32(game_sc + 0x110u);
}

static void nga_touch_apply_masks(Context *ctx) {
    static uint32_t sent_mask = 0u;

    uint32_t want = 0u;
    if (nga_touch_moving) {
        uint32_t gmode = nga_in_gameplay() ? nga_get_game_mode() : 0u;
        if (gmode > 1u) {
            /* In scripted/cannon/rocket/wheel modes (Game+0x110 > 1), send true 4-way
               directional keys from the 2D analog vector so aiming up/down/left/right
               works properly instead of always pulsing Up. */
            if (nga_touch_ay > 0.30f) want |= 0x00020000u;
            else if (nga_touch_ay < -0.30f) want |= 0x00040000u;
            if (nga_touch_ax < -0.30f) want |= 0x00080000u;
            else if (nga_touch_ax > 0.30f) want |= 0x00100000u;
        } else {
            /* Hold Forward so Game::vfunc_3 computes the exact camera-forward force
               magnitude, which nga_speed_cap_trampoline then redirects along the true
               2D analog drag/stick/gyro vector without rotating the camera! */
            want |= 0x00020000u;
        }
    }
    /* Rotation (zone 1/2/5) works simultaneously with movement in all touch modes:
       in TOUCH DRAG (0), a single finger dragging only moves (zone 0), while a
       second finger on the left/right side rotates the camera (zone 1/2). */
    want |= nga_touch_rot_mask;
#ifdef __ANDROID__
    /* In GYRO TILT mode (2), tilting left/right also proportionally pulses the native
       Left/Right turn keys via a smooth accumulator so small tilts steer & rotate
       gently instead of snapping to 100% turn speed. Manual edge touch overrides. */
    if (nga_touch_mode == 2 && nga_touch_rot_mask == 0u && nga_gyro_turn_rate != 0.0f) {
        static float gyro_turn_accum = 0.0f;
        static int gyro_turn_dir = 0;
        int dir = (nga_gyro_turn_rate > 0.0f) ? 1 : -1;
        if (dir != gyro_turn_dir) { gyro_turn_accum = 0.0f; gyro_turn_dir = dir; }
        gyro_turn_accum += fabsf(nga_gyro_turn_rate);
        if (gyro_turn_accum >= 1.0f) {
            gyro_turn_accum -= 1.0f;
            want |= (dir > 0) ? 0x00100000u : 0x00080000u;
        }
    }
#endif
    uint32_t diff = want ^ sent_mask;
    if (diff) {
        for (uint32_t bit = 0x00020000u; bit <= 0x00100000u; bit <<= 1) {
            if (diff & bit) nga_send_key(ctx, bit, (want & bit) != 0);
        }
        sent_mask = want;
    }
    uint64_t now = nga_monotonic_ns();
    if (nga_touch_jump_until_ns && now >= nga_touch_jump_until_ns) {
        nga_touch_jump_until_ns = 0u;
        nga_send_key(ctx, 0x01000000u, 0);
    }
    if (nga_touch_pulse_until_ns && now >= nga_touch_pulse_until_ns) {
        nga_touch_pulse_until_ns = 0u;
        if (nga_touch_pulse_bit) {
            nga_send_key(ctx, nga_touch_pulse_bit, 0);
            nga_touch_pulse_bit = 0u;
        }
    }
}

#ifdef __ANDROID__
static void nga_update_gyro_movement(void) {
    if (nga_touch_mode != 2) return;
    if (!nga_in_gameplay() || nga_menu_open) {
        nga_gyro_calibrated = 0;
        nga_touch_moving = 0;
        nga_touch_ax = 0.0f; nga_touch_ay = 0.0f; nga_touch_mag = 0.0f;
        nga_gyro_turn_rate = 0.0f;
        return;
    }
    if (!nga_accel_sensor) return;
    SDL_UpdateSensors();
    float d[3] = {0.0f, 0.0f, 0.0f};
    if (!SDL_GetSensorData(nga_accel_sensor, d, 3)) return;
    float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 1.0f) return;
    float gx = d[0] / len, gy = d[1] / len, gz = d[2] / len;

    if (!nga_gyro_calibrated) {
        nga_gyro_gf[0] = nga_gyro_g0[0] = gx;
        nga_gyro_gf[1] = nga_gyro_g0[1] = gy;
        nga_gyro_gf[2] = nga_gyro_g0[2] = gz;
        nga_gyro_calibrated = 1;
    } else {
        /* Smooth exponential low-pass filter kills tap shock & hand jitter. */
        float alpha = (float)nga_gyro_smooth * 0.01f;
        if (alpha < 0.05f) alpha = 0.05f;
        if (alpha > 1.0f) alpha = 1.0f;
        nga_gyro_gf[0] += (gx - nga_gyro_gf[0]) * alpha;
        nga_gyro_gf[1] += (gy - nga_gyro_gf[1]) * alpha;
        nga_gyro_gf[2] += (gz - nga_gyro_gf[2]) * alpha;
        float fl = sqrtf(nga_gyro_gf[0] * nga_gyro_gf[0] +
                         nga_gyro_gf[1] * nga_gyro_gf[1] +
                         nga_gyro_gf[2] * nga_gyro_gf[2]);
        if (fl > 0.001f) { nga_gyro_gf[0] /= fl; nga_gyro_gf[1] /= fl; nga_gyro_gf[2] /= fl; }
    }

    /* Orthonormal tangent basis around neutral unit gravity vector g0:
       works identically at any holding angle (flat, 45 deg, upright, or lying down)
       with zero gimbal lock.
       In landscape (ROTATION_90): +Y increases when tilting right side down,
       and e_fwd = cross(e_right, g0) increases when tilting top edge forward. */
    float sign = 1.0f;
    SDL_DisplayID did = SDL_GetDisplayForWindow(nga_window);
    if (did && SDL_GetCurrentDisplayOrientation(did) == SDL_ORIENTATION_LANDSCAPE_FLIPPED) {
        sign = -1.0f;
    }
    float g0x = nga_gyro_g0[0], g0y = nga_gyro_g0[1], g0z = nga_gyro_g0[2];
    /* Project u_right = (0, sign, 0) orthogonal to g0 */
    float dot_rg = sign * g0y;
    float rx = -dot_rg * g0x;
    float ry = sign - dot_rg * g0y;
    float rz = -dot_rg * g0z;
    float rlen = sqrtf(rx * rx + ry * ry + rz * rz);
    if (rlen < 0.05f) return;
    rx /= rlen; ry /= rlen; rz /= rlen;

    /* e_fwd = cross(e_right, g0) */
    float fx = ry * g0z - rz * g0y;
    float fy = rz * g0x - rx * g0z;
    float fz = rx * g0y - ry * g0x;

    float sin_lr = nga_gyro_gf[0] * rx + nga_gyro_gf[1] * ry + nga_gyro_gf[2] * rz;
    float sin_fb = nga_gyro_gf[0] * fx + nga_gyro_gf[1] * fy + nga_gyro_gf[2] * fz;

    /* Live tunable axis sensitivities (degrees -> sin(rad)) */
    const float deg2rad = 3.14159265f / 180.0f;
    float full_lr = sinf(((float)nga_gyro_lr_deg * 0.1f) * deg2rad);
    float full_fb = sinf(((float)nga_gyro_fb_deg * 0.1f) * deg2rad);
    if (full_lr < 0.02f) full_lr = 0.02f;
    if (full_fb < 0.02f) full_fb = 0.02f;
    float ex = sin_lr / full_lr;
    float ey = sin_fb / full_fb;
    float emag = sqrtf(ex * ex + ey * ey);

    float dz = (float)nga_gyro_move_dz * 0.01f;
    if (emag > dz) {
        float denom = 1.0f - dz;
        float t = (denom > 0.05f) ? ((emag - dz) / denom) : 1.0f;
        if (t > 1.0f) t = 1.0f;
        nga_touch_ax = (ex / emag) * t;
        nga_touch_ay = (ey / emag) * t;
        nga_touch_mag = t;
        nga_touch_moving = 1;
    } else {
        nga_touch_ax = 0.0f;
        nga_touch_ay = 0.0f;
        nga_touch_mag = 0.0f;
        nga_touch_moving = 0;
    }

    /* Proportional left/right camera steering (fractional duty cycle of native L/R arrows). */
    float abs_ex = fabsf(ex);
    float turn_dz = (float)nga_gyro_turn_dz * 0.01f;
    float tmin = (float)nga_gyro_turn_min * 0.01f;
    float tmax = (float)nga_gyro_turn_max * 0.01f;
    if (tmax > 0.001f && abs_ex > turn_dz) {
        float denom = 1.0f - turn_dz;
        float u = (denom > 0.05f) ? ((abs_ex - turn_dz) / denom) : 1.0f;
        if (u > 1.0f) u = 1.0f;
        float span = (tmax > tmin) ? (tmax - tmin) : 0.0f;
        float rate = tmin + span * (0.45f * u + 0.55f * u * u);
        if (rate > 1.0f) rate = 1.0f;
        nga_gyro_turn_rate = (ex > 0.0f) ? rate : -rate;
    } else {
        nga_gyro_turn_rate = 0.0f;
    }
}

static void nga_draw_touch_hud(void) {
    if (!nga_in_gameplay() || nga_menu_open || !nga_window || !gles_ready) return;
    if (nga_touch_mode == 0 || nga_touch_hud_hidden) return; /* clean in TOUCH DRAG or when gamepad active */

    int rw = 480, rh = 640;
    SDL_GetWindowSizeInPixels(nga_window, &rw, &rh);
    gles_ui_begin(rw, rh);
    float fw = (float)rw, fh = (float)rh;

    /* Top-left Pause icon (cell 5) */
    float p_sz = fh * 0.115f;
    gles_ui_draw_icon(5, fw * 0.02f, fh * 0.03f, p_sz, p_sz, 0.85f, 0);

    if (nga_touch_mode == 1) {
        /* Left Virtual Analog Stick (Movement): floats under finger while held, rests at (0.15, 0.72) */
        float lr = fh * 0.175f;
        float lcx = fw * 0.15f, lcy = fh * 0.72f;
        float rr = fh * 0.155f;
        float rcx = fw * 0.85f, rcy = fh * 0.72f;
        for (int i = 0; i < 8; i++) {
            if (!nga_fingers[i].active) continue;
            if (nga_fingers[i].zone == 4) {
                lcx = nga_fingers[i].x0 * fw;
                lcy = nga_fingers[i].y0 * fh;
                if (lcx < lr) lcx = lr;
                if (lcx > fw * 0.50f) lcx = fw * 0.50f;
                if (lcy < lr) lcy = lr;
                if (lcy > fh - lr) lcy = fh - lr;
            } else if (nga_fingers[i].zone == 5) {
                rcx = nga_fingers[i].x0 * fw;
                rcy = nga_fingers[i].y0 * fh;
                if (rcx < fw * 0.55f) rcx = fw * 0.55f;
                if (rcx > fw - rr) rcx = fw - rr;
                if (rcy < rr) rcy = rr;
                if (rcy > fh - rr) rcy = fh - rr;
            }
        }
        gles_ui_draw_icon(0, lcx - lr, lcy - lr, lr * 2.0f, lr * 2.0f, 0.88f, 0);
        float kr = lr * 0.44f;
        float lkx = lcx + nga_touch_ax * (lr * 0.66f);
        float lky = lcy - nga_touch_ay * (lr * 0.66f);
        gles_ui_draw_icon(1, lkx - kr, lky - kr, kr * 2.0f, kr * 2.0f, 0.92f, 0);

        /* Right Virtual Analog Stick (Camera Rotate L/R): cell 2 track + cell 1 knob */
        gles_ui_draw_icon(2, rcx - rr, rcy - rr, rr * 2.0f, rr * 2.0f, 0.88f, 0);
        float rkr = rr * 0.40f;
        float rkx = rcx + nga_rstick_ax * (rr * 0.52f);
        gles_ui_draw_icon(1, rkx - rkr, rcy - rkr, rkr * 2.0f, rkr * 2.0f, 0.92f, 0);

        /* JUMP icon (cell 3) */
        float j_sz = fh * 0.19f;
        gles_ui_draw_icon(3, fw * 0.685f - j_sz * 0.5f, fh * 0.78f - j_sz * 0.5f, j_sz, j_sz, 0.90f, 0);

        /* FORM icon (cell 4) */
        float f_sz = fh * 0.145f;
        gles_ui_draw_icon(4, fw * 0.87f - f_sz * 0.5f, fh * 0.41f - f_sz * 0.5f, f_sz, f_sz, 0.88f, 0);
    } else if (nga_touch_mode == 2) {
        /* Subtle left/right edge rotate chevrons (cell 7) */
        float c_sz = fh * 0.14f;
        gles_ui_draw_icon(7, fw * 0.01f, fh * 0.50f - c_sz * 0.5f, c_sz, c_sz, 0.70f, 0);
        gles_ui_draw_icon(7, fw * 0.99f - c_sz, fh * 0.50f - c_sz * 0.5f, c_sz, c_sz, 0.70f, 1);

        /* JUMP icon (cell 3) */
        float j_sz = fh * 0.19f;
        gles_ui_draw_icon(3, fw * 0.81f - j_sz * 0.5f, fh * 0.80f - j_sz * 0.5f, j_sz, j_sz, 0.90f, 0);

        /* FORM icon (cell 4) */
        float f_sz = fh * 0.145f;
        gles_ui_draw_icon(4, fw * 0.81f - f_sz * 0.5f, fh * 0.54f - f_sz * 0.5f, f_sz, f_sz, 0.88f, 0);

        /* Recenter Gyro crosshair icon top-right (cell 6) */
        gles_ui_draw_icon(6, fw * 0.98f - p_sz, fh * 0.03f, p_sz, p_sz, 0.88f, 0);

        /* Live mini tilt indicator (bottom-left): sleek mini ring + moving white dot */
        float gcx = fw * 0.15f, gcy = fh * 0.82f, gr = fh * 0.105f;
        gles_ui_draw_icon(0, gcx - gr, gcy - gr, gr * 2.0f, gr * 2.0f, 0.72f, 0);
        float dkr = gr * 0.36f;
        float dkx = gcx + nga_touch_ax * (gr * 0.66f);
        float dky = gcy - nga_touch_ay * (gr * 0.66f);
        gles_ui_draw_icon(1, dkx - dkr, dky - dkr, dkr * 2.0f, dkr * 2.0f, 0.90f, 0);
    }
}
#endif

static void nga_touch_recompute_gameplay(void) {
    nga_touch_rot_mask = 0u;
#ifdef __ANDROID__
    nga_rstick_ax = 0.0f;
#endif
    if (nga_touch_mode != 2) {
        nga_touch_moving = 0;
        nga_touch_ax = 0.0f;
        nga_touch_ay = 0.0f;
        nga_touch_mag = 0.0f;
    }
    int ww = 480, wh = 640;
    if (nga_window) SDL_GetWindowSizeInPixels(nga_window, &ww, &wh);
    float asp = (wh > 0) ? ((float)ww / (float)wh) : 1.0f;

    for (int i = 0; i < 8; i++) {
        if (!nga_fingers[i].active) continue;
        if (nga_fingers[i].zone == 1) {
            nga_touch_rot_mask |= 0x00080000u;
        } else if (nga_fingers[i].zone == 2) {
            nga_touch_rot_mask |= 0x00100000u;
        } else if (nga_fingers[i].zone == 0 && nga_touch_mode == 0 && nga_fingers[i].swiped == 0) {
            const float R = 0.25f;
            float dx = (nga_fingers[i].x - nga_fingers[i].x0) * asp;
            float dy = (nga_fingers[i].y - nga_fingers[i].y0);
            float ax = dx / R;
            float ay = -dy / R;
            float mag = sqrtf(ax * ax + ay * ay);
            if (mag > 0.08f) {
                if (mag > 1.0f) { ax /= mag; ay /= mag; mag = 1.0f; }
                nga_touch_ax = ax;
                nga_touch_ay = ay;
                nga_touch_mag = mag;
                nga_touch_moving = 1;
            }
        } else if (nga_fingers[i].zone == 4 && nga_touch_mode == 1) {
            /* Floating left virtual analog stick: neutral center snaps under initial touch (x0, y0) */
            const float R = 0.17f;
            float dx = (nga_fingers[i].x - nga_fingers[i].x0) * asp;
            float dy = (nga_fingers[i].y - nga_fingers[i].y0);
            float ax = dx / R;
            float ay = -dy / R;
            float mag = sqrtf(ax * ax + ay * ay);
            if (mag > 0.10f) {
                if (mag > 1.0f) { ax /= mag; ay /= mag; mag = 1.0f; }
                nga_touch_ax = ax;
                nga_touch_ay = ay;
                nga_touch_mag = mag;
                nga_touch_moving = 1;
            }
        } else if (nga_fingers[i].zone == 5 && nga_touch_mode == 1) {
            /* Floating right virtual analog stick: neutral center snaps under initial touch (x0, y0) */
            const float R = 0.15f;
            float dx = (nga_fingers[i].x - nga_fingers[i].x0) * asp;
            float ax = dx / R;
            if (ax < -1.0f) ax = -1.0f;
            if (ax > 1.0f) ax = 1.0f;
#ifdef __ANDROID__
            nga_rstick_ax = ax;
#endif
            if (ax < -0.22f) nga_touch_rot_mask |= 0x00080000u;
            else if (ax > 0.22f) nga_touch_rot_mask |= 0x00100000u;
        }
    }
}

/* Direct tap-to-select for Bounce3D's in-game Menus (Main Menu, Options, Pause, etc.):
   Hit-tests touch (fx, fy) in [0..1] against currentPage->softkeys[] and items[] using
   exact MenuItem::getRect geometry, selects the tapped item, and immediately activates it. */
static int nga_menu_try_direct_tap(Context *ctx, float fx, float fy) {
    if (!nga_active_menu || nga_active_menu < HEAP_BASE || nga_active_menu >= HEAP_BASE + HEAP_SIZE) return 0;
    if (nga_frame_count > nga_active_menu_frame + 3u) return 0;
    uint32_t state = guest_read32(nga_active_menu + 0x8Cu);
    if (state != 1u) return 0; /* only when menu page is active */
    uint32_t page = guest_read32(nga_active_menu + 0x80u);
    if (page < HEAP_BASE || page >= HEAP_BASE + HEAP_SIZE - 0x90u) return 0;

    int32_t px = (int32_t)(fx * (float)nga_fb_w + 0.5f);
    int32_t py = (int32_t)(fy * (float)nga_fb_h + 0.5f);

    /* 1) Check softkeys[0..1] first (no scroll offset) */
    uint32_t sk_arr = guest_read32(page + 0x50u);
    int32_t sk_cnt = (int32_t)guest_read32(page + 0x54u);
    if (sk_arr >= HEAP_BASE && sk_arr < HEAP_BASE + HEAP_SIZE && sk_cnt > 0 && sk_cnt <= 4) {
        for (int32_t k = 0; k < sk_cnt; k++) {
            uint32_t it = guest_read32(sk_arr + (uint32_t)k * 4u);
            if (it < HEAP_BASE || it >= HEAP_BASE + HEAP_SIZE - 0x80u) continue;
            if (guest_read32(it + 0x4Cu) & 8u) continue; /* hidden */
            int32_t va = (int32_t)guest_read32(it + 0x08u);
            int32_t ha = (int32_t)guest_read32(it + 0x0Cu);
            int32_t x  = (int32_t)guest_read32(it + 0x20u) + (int32_t)guest_read32(it + 0x28u);
            int32_t y  = (int32_t)guest_read32(it + 0x24u) + (int32_t)guest_read32(it + 0x2Cu);
            int32_t w  = (int32_t)guest_read32(it + 0x30u);
            int32_t h  = (int32_t)guest_read32(it + 0x34u);
            int32_t l = x, r = x + w, t = y, b = y + h;
            if (va == 1) { t -= h >> 1; b -= h >> 1; } else if (va == 2) { t -= h; b -= h; }
            if (ha == 1) { l -= w >> 1; r -= w >> 1; } else if (ha == 2) { l -= w; r -= w; }
            if (px >= l - 12 && px <= r + 12 && py >= t - 10 && py <= b + 10) {
                nga_touch_pulse_key(ctx, (k == 0) ? 0x00001000u : 0x00002000u, 80);
                return 1;
            }
        }
    }

    /* 2) Check selectable menu items[0..itemCount-1] */
    uint32_t arr = guest_read32(page + 0x44u);
    int32_t cnt = (int32_t)guest_read32(page + 0x48u);
    if (arr < HEAP_BASE || arr >= HEAP_BASE + HEAP_SIZE || cnt <= 0 || cnt > 64) return 0;
    float scx = nga_read_f32(page + 0x64u);
    float scy = nga_read_f32(page + 0x68u);
    int32_t sdx = (int32_t)floorf(scx + 0.5f);
    int32_t sdy = (int32_t)floorf(scy + 0.5f);

    int32_t hit = -1;
    int32_t hit_l = 0, hit_r = 0;
    for (int32_t i = 0; i < cnt; i++) {
        uint32_t it = guest_read32(arr + (uint32_t)i * 4u);
        if (it < HEAP_BASE || it >= HEAP_BASE + HEAP_SIZE - 0x80u) continue;
        if (guest_read32(it + 0x4Cu) & 9u) continue; /* non-selectable or hidden */
        int32_t va = (int32_t)guest_read32(it + 0x08u);
        int32_t ha = (int32_t)guest_read32(it + 0x0Cu);
        int32_t x  = (int32_t)guest_read32(it + 0x20u) + (int32_t)guest_read32(it + 0x28u) + sdx;
        int32_t y  = (int32_t)guest_read32(it + 0x24u) + (int32_t)guest_read32(it + 0x2Cu) + sdy;
        int32_t w  = (int32_t)guest_read32(it + 0x30u);
        int32_t h  = (int32_t)guest_read32(it + 0x34u);
        if (w <= 0 || h <= 0) continue;
        int32_t l = x, r = x + w, t = y, b = y + h;
        if (va == 1) { t -= h >> 1; b -= h >> 1; } else if (va == 2) { t -= h; b -= h; }
        if (ha == 1) { l -= w >> 1; r -= w >> 1; } else if (ha == 2) { l -= w; r -= w; }
        if (px >= l - 16 && px <= r + 16 && py >= t - 5 && py <= b + 5) {
            hit = i;
            hit_l = l;
            hit_r = r;
            break;
        }
    }
    if (hit < 0) return 0;

    /* Directly update MenuPage->selectedIndex (+0x60) and item->isSelected (+0x54) */
    int32_t old = (int32_t)guest_read32(page + 0x60u);
    if (old >= 0 && old < cnt && old != hit) {
        uint32_t old_it = guest_read32(arr + (uint32_t)old * 4u);
        if (old_it >= HEAP_BASE && old_it < HEAP_BASE + HEAP_SIZE - 0x60u) {
            host_write8(ctx, old_it + 0x54u, 0u);
        }
    }
    uint32_t hit_it = guest_read32(arr + (uint32_t)hit * 4u);
    guest_write32(page + 0x60u, (uint32_t)hit);
    host_write8(ctx, hit_it + 0x54u, 1u);

    /* Activate the tapped item immediately (or adjust Left/Right for volume sliders). */
    uint32_t cmd = guest_read32(hit_it + 0x10u);
    uint32_t target_pg = guest_read32(hit_it + 0x14u);
    if (cmd == 0u && target_pg == 0xFFFFFFFFu) {
        int32_t mid = (hit_l + hit_r) / 2;
        nga_touch_pulse_key(ctx, (px < mid) ? 0x00080000u : 0x00100000u, 70);
    } else {
        nga_touch_pulse_key(ctx, 0x00010000u, 80);
    }
    return 1;
}

static void nga_handle_touch_event(Context *ctx, const SDL_Event *ev) {
    uint64_t now = nga_monotonic_ns();
    int gameplay = nga_in_gameplay();

    if (ev->type == SDL_EVENT_FINGER_DOWN) {
        nga_last_input_is_gamepad = 0;
#ifdef __ANDROID__
        nga_touch_hud_hidden = 0;
#endif
        float fx = ev->tfinger.x, fy = ev->tfinger.y;
        int slot = -1;
        for (int i = 0; i < 8; i++) {
            if (!nga_fingers[i].active) { slot = i; break; }
        }
        if (slot < 0) return;
        NgaTouchFinger *f = &nga_fingers[slot];
        f->active = 1;
        f->id = ev->tfinger.fingerID;
        f->x0 = f->x = fx;
        f->y0 = f->y = fy;
        f->t0_ns = now;
        f->swiped = 0;

        if (!gameplay) {
            f->zone = 3;
            /* Direct tap on any Menu text item or softkey! */
            if (nga_menu_try_direct_tap(ctx, fx, fy)) {
                f->swiped = 1;
            } else if (fy > 0.82f && fx < 0.30f) {
                f->swiped = 1;
                nga_touch_pulse_key(ctx, 0x00001000u, 80);
            } else if (fy > 0.82f && fx > 0.70f) {
                f->swiped = 1;
                nga_touch_pulse_key(ctx, 0x00002000u, 80);
            }
        } else if (nga_touch_mode == 1) {
            /* DUAL ANALOG mode */
            if (fy < 0.16f && fx < 0.12f) {
                f->zone = 3;
                nga_touch_pulse_key(ctx, 0x00001000u, 80); /* Pause */
            } else if (fx >= 0.60f && fx <= 0.77f && fy >= 0.65f && fy <= 0.92f) {
                f->zone = 6; /* JUMP button */
                nga_send_key(ctx, 0x01000000u, 1);
            } else if (fx >= 0.78f && fx <= 0.96f && fy >= 0.30f && fy <= 0.50f) {
                f->zone = 3;
                nga_touch_pulse_key(ctx, 0x02000000u, 90); /* FORM button */
            } else if (fx < 0.50f) {
                f->zone = 4; /* Floating Left Virtual Analog Stick (Move) anywhere on left half */
            } else if (fx > 0.75f && fy > 0.50f) {
                f->zone = 5; /* Right Virtual Analog Stick (Rotate L/R) */
            } else {
                f->zone = 3;
            }
            nga_touch_recompute_gameplay();
        } else if (nga_touch_mode == 2) {
            /* GYRO TILT mode: tilt moves, touch jumps & rotates */
            if (fy < 0.16f && fx < 0.12f) {
                f->zone = 3;
                nga_touch_pulse_key(ctx, 0x00001000u, 80); /* Pause */
            } else if (fy < 0.16f && fx > 0.85f) {
                f->zone = 3;
#ifdef __ANDROID__
                nga_gyro_calibrated = 0; /* ZERO / Recenter Gyro */
#endif
            } else if (fx >= 0.72f && fx <= 0.90f && fy >= 0.68f && fy <= 0.94f) {
                f->zone = 6; /* JUMP button */
                nga_send_key(ctx, 0x01000000u, 1);
            } else if (fx >= 0.72f && fx <= 0.90f && fy >= 0.44f && fy <= 0.64f) {
                f->zone = 3;
                nga_touch_pulse_key(ctx, 0x02000000u, 90); /* FORM button */
            } else if (fx < 0.10f) {
                f->zone = 1; /* Left 10% edge -> Rotate Left */
            } else if (fx > 0.90f) {
                f->zone = 2; /* Right 10% edge -> Rotate Right */
            } else {
                f->zone = 6; /* Tapping anywhere in middle also jumps in Gyro mode */
                nga_send_key(ctx, 0x01000000u, 1);
            }
            nga_touch_recompute_gameplay();
        } else {
            /* TOUCH DRAG mode (0):
               Left/Right 10% edges rotate camera (works with 1st or 2nd finger);
               middle 80% drags to move + double-tap to jump;
               two-finger tap in middle 80% changes form. */
            if (fx < 0.10f) {
                f->zone = 1; /* Very left 10% edge -> Rotate Left */
            } else if (fx > 0.90f) {
                f->zone = 2; /* Very right 10% edge -> Rotate Right */
            } else {
                f->zone = 0; /* Main 80% area -> Move / double-tap jump / 2-finger form */
                for (int i = 0; i < 8; i++) {
                    if (i != slot && nga_fingers[i].active && nga_fingers[i].zone == 0) {
                        if (!nga_touch_moving && (now - nga_fingers[i].t0_ns) < 220000000ull) {
                            /* Both fingers touched down together -> 2-finger Change Form tap */
                            f->swiped = 2;
                            nga_fingers[i].swiped = 2;
                        } else {
                            /* 1st finger is already dragging/moving -> 2nd finger in middle
                               can double-tap to JUMP without hijacking movement! */
                            f->swiped = 3;
                        }
                        break;
                    }
                }
            }
            nga_touch_recompute_gameplay();
        }
    } else if (ev->type == SDL_EVENT_FINGER_MOTION) {
        for (int i = 0; i < 8; i++) {
            if (nga_fingers[i].active && nga_fingers[i].id == ev->tfinger.fingerID) {
                nga_fingers[i].x = ev->tfinger.x;
                nga_fingers[i].y = ev->tfinger.y;
                if (nga_fingers[i].zone == 3 && !gameplay && !nga_fingers[i].swiped) {
                    float dx = nga_fingers[i].x - nga_fingers[i].x0;
                    float dy = nga_fingers[i].y - nga_fingers[i].y0;
                    if (fabsf(dy) > 0.055f && fabsf(dy) >= fabsf(dx)) {
                        nga_fingers[i].swiped = 1;
                        nga_touch_pulse_key(ctx, (dy < 0.0f) ? 0x00020000u : 0x00040000u, 70);
                    } else if (fabsf(dx) > 0.055f && fabsf(dx) > fabsf(dy)) {
                        nga_fingers[i].swiped = 1;
                        nga_touch_pulse_key(ctx, (dx < 0.0f) ? 0x00080000u : 0x00100000u, 70);
                    }
                } else if (gameplay) {
                    nga_touch_recompute_gameplay();
                }
                break;
            }
        }
    } else if (ev->type == SDL_EVENT_FINGER_UP || ev->type == SDL_EVENT_FINGER_CANCELED) {
        for (int i = 0; i < 8; i++) {
            if (nga_fingers[i].active && nga_fingers[i].id == ev->tfinger.fingerID) {
                NgaTouchFinger f = nga_fingers[i];
                nga_fingers[i].active = 0;
                if (f.zone == 6) {
                    nga_send_key(ctx, 0x01000000u, 0);
                }
                float dist = sqrtf((f.x - f.x0) * (f.x - f.x0) + (f.y - f.y0) * (f.y - f.y0));
                uint64_t dur_ms = (now - f.t0_ns) / 1000000ull;
                if (f.zone == 0 && gameplay && f.swiped == 2 && dur_ms < 320 && dist < 0.06f) {
                    /* Two-finger tap in play area -> Change Form! (debounced so lifting both fires once) */
                    static uint64_t last_2f_form_ns = 0u;
                    if (!last_2f_form_ns || (now - last_2f_form_ns) > 300000000ull) {
                        last_2f_form_ns = now;
                        nga_touch_pulse_key(ctx, 0x02000000u, 90);
                    }
                } else if (f.zone == 0 && gameplay && f.swiped != 2 && dur_ms < 260 && dist < 0.045f) {
                    /* Quick tap in play area: check for double-tap -> Jump! */
                    float tap_dist = sqrtf((f.x - nga_last_tap_x) * (f.x - nga_last_tap_x) +
                                           (f.y - nga_last_tap_y) * (f.y - nga_last_tap_y));
                    if (nga_last_tap_ns && (now - nga_last_tap_ns) < 340000000ull && tap_dist < 0.20f) {
                        nga_last_tap_ns = 0u;
                        nga_touch_jump_until_ns = now + 120000000ull;
                        nga_send_key(ctx, 0x01000000u, 1);
                    } else {
                        nga_last_tap_ns = now;
                        nga_last_tap_x = f.x;
                        nga_last_tap_y = f.y;
                    }
                } else if (f.zone == 3 && !gameplay && !f.swiped && dur_ms < 350 && dist < 0.05f) {
                    /* Menu tap navigation */
                    if (f.y < 0.30f) {
                        nga_touch_pulse_key(ctx, 0x00020000u, 70); /* Up */
                    } else if (f.y > 0.70f && f.y <= 0.82f) {
                        nga_touch_pulse_key(ctx, 0x00040000u, 70); /* Down */
                    } else {
                        uint32_t k = nga_enter_should_press_lsk() ? 0x00001000u : 0x00010000u;
                        nga_touch_pulse_key(ctx, k, 80); /* Confirm / Select */
                    }
                }
                nga_touch_recompute_gameplay();
                break;
            }
        }
    }
}

static void nga_audio_pump(Context *ctx) {
    if (!nga_audio_cb_obj || !nga_audio_pcm_addr || !hle_audio_buffer) return;
    if (nga_audio_pending_open) {
        nga_audio_pending_open = 0;
        nga_audio_opened = 1;
        uint32_t vt0 = guest_read32(nga_audio_cb_obj);
        uint32_t cb0 = vt0 ? guest_read32(vt0) : 0;
        if (cb0) hle_call_guest3(ctx, cb0, nga_audio_cb_obj, hle_audio_buffer, 0u);
    }
    if (!nga_audio_playing) return;
    nga_audio_ensure();
    const char *dump_path = getenv("NGA_AUDIO_DUMP");
    if (!nga_sdl_audio && !dump_path) return;

    int queued = nga_sdl_audio ? SDL_GetAudioStreamQueued(nga_sdl_audio) : 0;
    int target = nga_sdl_audio ? 1536 : 768; /* ~96 ms at 8000 Hz mono S16 */
    int max_chunks = nga_sdl_audio ? 4 : 1;
    uint32_t vt = guest_read32(nga_audio_cb_obj);
    uint32_t cb_fn = vt ? guest_read32(vt) : 0;
    if (!cb_fn) return;

    static FILE *dump_fp = NULL;
    static int dump_done = 0;
    if (dump_path && !dump_fp && !dump_done) {
        dump_fp = fopen(dump_path, "wb");
        if (!dump_fp) dump_done = 1;
    }

    for (int ch = 0; ch < max_chunks && queued < target; ch++) {
        nga_audio_bytes_written = 0;
        hle_call_guest3(ctx, cb_fn, nga_audio_cb_obj, hle_audio_buffer, 4u);
        uint32_t n = nga_audio_bytes_written;
        if (n == 0 || n > 0x1000u) break;

        uint8_t buf[0x1000];
        if (nga_audio_muted) {
            memset(buf, 0, n);
        } else {
            for (uint32_t i = 0; i < n;) {
                uint32_t addr = nga_audio_pcm_addr + i;
                uint32_t off = addr & (PAGE_SIZE - 1u);
                uint32_t len = PAGE_SIZE - off;
                if (len > n - i) len = n - i;
                const uint8_t *page = read_pages[addr >> PAGE_SHIFT];
                if (page) memcpy(buf + i, page + off, len);
                else for (uint32_t j = 0; j < len; ++j) buf[i+j] = host_read8(ctx, addr+j);
                i += len;
            }
        }
        if (nga_sdl_audio) SDL_PutAudioStreamData(nga_sdl_audio, buf, (int)n);
        if (dump_fp) { fwrite(buf, 1, n, dump_fp); fflush(dump_fp); }
        queued += (int)n;
    }
}

static void nga_poll_events(Context *ctx) {
    if (nga_window_failed || !nga_window) return;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_EVENT_QUIT) {
            fprintf(stderr, "sdl: window closed, stopping\n");
            nga_logf("SDL_EVENT_QUIT in nga_poll_events (normal window close)");
            nga_clean_exit = 1;
            exit(0);
        }
        if (ev.type == SDL_EVENT_WINDOW_RESIZED || ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            /* Defer FBO recreation until after the already-rendered frame is composited
               and swapped, otherwise gles_recreate_fbo() clears gles_fbo to black right
               before gles_composite_to_screen(), causing black flickering while dragging. */
            nga_pending_resize = 1;
            continue;
        }
        if (ev.type == SDL_EVENT_GAMEPAD_ADDED) {
            if (!nga_gamepad) {
                nga_gamepad = SDL_OpenGamepad(ev.gdevice.which);
                if (nga_gamepad) fprintf(stderr, "sdl: gamepad connected: %s\n", SDL_GetGamepadName(nga_gamepad));
            }
            continue;
        }
        if (ev.type == SDL_EVENT_GAMEPAD_REMOVED) {
            if (nga_gamepad && SDL_GetGamepadID(nga_gamepad) == ev.gdevice.which) {
                fprintf(stderr, "sdl: gamepad disconnected\n");
                SDL_CloseGamepad(nga_gamepad);
                nga_gamepad = NULL;
                if (nga_gp_stick_mask) {
                    for (uint32_t bit = 0x00020000u; bit <= 0x00100000u; bit <<= 1) {
                        if (nga_gp_stick_mask & bit) nga_send_key(ctx, bit, 0);
                    }
                    nga_gp_stick_mask = 0;
                }
            }
            continue;
        }
        if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat && ev.key.scancode == SDL_SCANCODE_TAB) {
            nga_menu_open = !nga_menu_open;
            continue;
        }
        if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && ev.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) {
            nga_menu_open = !nga_menu_open;
            continue;
        }
        if (nga_menu_open) continue;
        if (ev.type == SDL_EVENT_FINGER_DOWN || ev.type == SDL_EVENT_FINGER_MOTION ||
            ev.type == SDL_EVENT_FINGER_UP || ev.type == SDL_EVENT_FINGER_CANCELED) {
            nga_handle_touch_event(ctx, &ev);
            continue;
        }
        if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
            nga_last_input_is_gamepad = 0;
            SDL_Scancode sc = ev.key.scancode;
            uint32_t k = 0u;
            int custom_matched = 0;
            if (nga_in_gameplay()) {
                for (int bi = 0; bi < 6; bi++) {
                    if (sc == (SDL_Scancode)nga_kb_bind[bi]) { k = nga_bind_ngi_bits[bi]; custom_matched = 1; break; }
                }
            }
            if (!custom_matched) k = nga_scancode_to_ngi(sc);
            if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_AC_BACK) {
                /* Escape / Android Back pauses during live gameplay (LSK), and goes Back/Resume in menus (RSK). */
                k = nga_in_gameplay() ? 0x00001000u : 0x00002000u;
            } else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) {
                /* Enter confirms menus/popups/worldmap, but does NOT pause during live gameplay. */
                if (nga_in_gameplay()) k = 0u;
                else k = nga_enter_should_press_lsk() ? 0x00001000u : 0x00010000u;
            }
            if (k) nga_send_key(ctx, k, 1);
        } else if (ev.type == SDL_EVENT_KEY_UP) {
            SDL_Scancode sc = ev.key.scancode;
            for (int bi = 0; bi < 6; bi++) {
                if (sc == (SDL_Scancode)nga_kb_bind[bi]) nga_send_key(ctx, nga_bind_ngi_bits[bi], 0);
            }
            uint32_t k = nga_scancode_to_ngi(sc);
            if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_AC_BACK) {
                nga_send_key(ctx, 0x00001000u, 0);
                nga_send_key(ctx, 0x00002000u, 0);
            } else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) {
                nga_send_key(ctx, 0x00010000u, 0);
                nga_send_key(ctx, 0x00001000u, 0);
            } else if (k) {
                nga_send_key(ctx, k, 0);
            }
        } else if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
            int down = (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
            if (down) nga_last_input_is_gamepad = 1;
#ifdef __ANDROID__
            if (down) nga_touch_hud_hidden = 1;
#endif
            uint8_t btn = ev.gbutton.button;
            int gp_custom = 0;
            if (nga_in_gameplay()) {
                for (int bi = 0; bi < 6; bi++) {
                    if ((int)btn == nga_gp_bind[bi]) {
                        nga_send_key(ctx, nga_bind_ngi_bits[bi], down);
                        gp_custom = 1;
                        break;
                    }
                }
            } else if (!down) {
                for (int bi = 0; bi < 6; bi++) {
                    if ((int)btn == nga_gp_bind[bi]) nga_send_key(ctx, nga_bind_ngi_bits[bi], 0);
                }
            }
            if (gp_custom) {
                /* handled by custom gameplay binding */
            } else if (btn == SDL_GAMEPAD_BUTTON_DPAD_UP) nga_send_key(ctx, 0x00020000u, down);
            else if (btn == SDL_GAMEPAD_BUTTON_DPAD_DOWN) nga_send_key(ctx, 0x00040000u, down);
            else if (btn == SDL_GAMEPAD_BUTTON_DPAD_LEFT) nga_send_key(ctx, 0x00080000u, down);
            else if (btn == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) nga_send_key(ctx, 0x00100000u, down);
            else if (btn == SDL_GAMEPAD_BUTTON_SOUTH) { /* A / Cross */
                if (down) {
                    uint32_t k = nga_in_gameplay() ? 0x01000000u : (nga_enter_should_press_lsk() ? 0x00001000u : 0x00010000u);
                    nga_send_key(ctx, k, 1);
                } else {
                    nga_send_key(ctx, 0x01000000u, 0);
                    nga_send_key(ctx, 0x00010000u, 0);
                    nga_send_key(ctx, 0x00001000u, 0);
                }
            } else if (btn == SDL_GAMEPAD_BUTTON_EAST) { /* B / Circle */
                if (down) {
                    nga_send_key(ctx, nga_in_gameplay() ? 0x02000000u : 0x00002000u, 1);
                } else {
                    nga_send_key(ctx, 0x02000000u, 0);
                    nga_send_key(ctx, 0x00002000u, 0);
                }
            } else if (btn == SDL_GAMEPAD_BUTTON_WEST || btn == SDL_GAMEPAD_BUTTON_NORTH ||
                       btn == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) { /* X / Y / RB -> Change Form */
                nga_send_key(ctx, 0x02000000u, down);
            } else if (btn == SDL_GAMEPAD_BUTTON_START) { /* Start -> Pause / Resume */
                if (down) {
                    nga_send_key(ctx, nga_in_gameplay() ? 0x00001000u : 0x00002000u, 1);
                } else {
                    nga_send_key(ctx, 0x00001000u, 0);
                    nga_send_key(ctx, 0x00002000u, 0);
                }
            }
        } else if (ev.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
            const int dz = 12000;
            if (abs(ev.gaxis.value) > dz) nga_last_input_is_gamepad = 1;
#ifdef __ANDROID__
            if (abs(ev.gaxis.value) > dz) nga_touch_hud_hidden = 1;
#endif
            if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
                gp_lstick_mask &= ~(0x00080000u | 0x00100000u);
                if (ev.gaxis.value < -dz) gp_lstick_mask |= 0x00080000u;
                else if (ev.gaxis.value > dz) gp_lstick_mask |= 0x00100000u;
            } else if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
                gp_lstick_mask &= ~(0x00020000u | 0x00040000u);
                if (ev.gaxis.value < -dz) gp_lstick_mask |= 0x00020000u;
                else if (ev.gaxis.value > dz) gp_lstick_mask |= 0x00040000u;
            } else if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHTX) {
                gp_rstick_mask &= ~(0x00080000u | 0x00100000u);
                if (ev.gaxis.value < -dz) gp_rstick_mask |= 0x00080000u;
                else if (ev.gaxis.value > dz) gp_rstick_mask |= 0x00100000u;
            }
            uint32_t new_mask = gp_lstick_mask | gp_rstick_mask;
            uint32_t diff = new_mask ^ nga_gp_stick_mask;
            if (diff) {
                for (uint32_t bit = 0x00020000u; bit <= 0x00100000u; bit <<= 1) {
                    if (diff & bit) nga_send_key(ctx, bit, (new_mask & bit) != 0);
                }
                nga_gp_stick_mask = new_mask;
            }
        }
    }
}

#ifdef __ANDROID__
static void nga_draw_ctrl_picker(void) {
    int rw = 480, rh = 640;
    SDL_GetWindowSizeInPixels(nga_window, &rw, &rh);
    gles_ui_begin(rw, rh);
    float fw = (float)rw, fh = (float)rh;

    /* Dark translucent backdrop */
    gles_ui_rect(0, 0, fw, fh, 8, 12, 22, 205);

    if (nga_ctrl_picker_guide) {
        /* Detailed, large-illustration 2x2 Bounce Touch Controls quick-guide overlay */
        float pw = fw * 0.92f, ph = fh * 0.90f;
        float px = (fw - pw) * 0.5f, py = (fh - ph) * 0.5f;
        gles_ui_rect(px - 3.5f, py - 3.5f, pw + 7.0f, ph + 7.0f, 110, 175, 255, 255);
        gles_ui_rect(px, py, pw, ph, 16, 24, 42, 246);

        float ts = fh * 0.0044f;
        if (ts < 1.6f) ts = 1.6f;
        const char *gtitle = "HOW TO PLAY: BOUNCE TOUCH CONTROLS";
        float gtw = (float)strlen(gtitle) * 6.0f * ts;
        nga_draw_text(px + (pw - gtw) * 0.5f, py + ph * 0.035f, ts, gtitle, 255, 225, 95);
        gles_ui_rect(px + pw * 0.025f, py + ph * 0.115f, pw * 0.95f, 2.0f, 75, 115, 170, 255);

        static const char *g_hdr[4]  = { "MOVING", "ROTATING CAMERA", "JUMPING", "CHANGE FORM" };
        static const char *g_l1[4]   = {
            "HOLD & DRAG ANYWHERE",
            "HOLD LEFT OR RIGHT",
            "DOUBLE-TAP ANYWHERE",
            "TAP WITH TWO FINGERS",
        };
        static const char *g_l2[4]   = {
            "IN THE MIDDLE TO ROLL",
            "EDGE OF SCREEN",
            "IN THE MIDDLE TO JUMP",
            "TO SWITCH BALL FORM",
        };

        float gx_gap = pw * 0.02f, gy_gap = ph * 0.025f;
        float box_w = (pw - pw * 0.05f - gx_gap) * 0.5f;
        float box_h = ph * 0.295f;
        float bx0 = px + pw * 0.025f;
        float by0 = py + ph * 0.14f;

        float hs = fh * 0.0030f;
        if (hs < 1.2f) hs = 1.2f;
        float ds = fh * 0.0022f;
        if (ds < 1.0f) ds = 1.0f;

        float box_x[4], box_y[4];
        for (int i = 0; i < 4; i++) {
            int col = i % 2, row = i / 2;
            box_x[i] = bx0 + col * (box_w + gx_gap);
            box_y[i] = by0 + row * (box_h + gy_gap);
            gles_ui_rect(box_x[i] - 1.5f, box_y[i] - 1.5f, box_w + 3.0f, box_h + 3.0f, 80, 125, 185, 220);
            gles_ui_rect(box_x[i], box_y[i], box_w, box_h, 24, 38, 64, 240);

            float text_x = box_x[i] + box_w * 0.49f;
            nga_draw_text(text_x, box_y[i] + box_h * 0.16f, hs, g_hdr[i], 255, 225, 105);
            nga_draw_text(text_x, box_y[i] + box_h * 0.46f, ds, g_l1[i], 235, 244, 255);
            nga_draw_text(text_x, box_y[i] + box_h * 0.67f, ds, g_l2[i], 175, 215, 245);
        }

        const char *pnote = "TIP: PRESS YOUR PHONE BACK BUTTON ANYTIME TO PAUSE OR OPEN SETTINGS";
        float ps = fh * 0.0022f;
        if (ps < 1.0f) ps = 1.0f;
        nga_draw_text(px + (pw - (float)strlen(pnote) * 6.0f * ps) * 0.5f,
                      py + ph * 0.785f, ps, pnote, 155, 225, 185);

        /* Bottom buttons: BACK (left) and START PLAYING (right) */
        float bw = pw * 0.25f, bh = ph * 0.115f, by = py + ph * 0.855f;
        nga_guide_btn_x[0] = px + pw * 0.16f;
        nga_guide_btn_y[0] = by;
        nga_guide_btn_w[0] = bw;
        nga_guide_btn_h[0] = bh;
        gles_ui_rect(nga_guide_btn_x[0], by, bw, bh, 50, 66, 94, 245);
        const char *b0 = "BACK";
        float bs = fh * 0.0033f;
        if (bs < 1.2f) bs = 1.2f;
        nga_draw_text(nga_guide_btn_x[0] + (bw - (float)strlen(b0) * 6.0f * bs) * 0.5f,
                      by + (bh - 7.0f * bs) * 0.5f, bs, b0, 230, 238, 250);

        float bw1 = pw * 0.38f;
        nga_guide_btn_x[1] = px + pw * 0.48f;
        nga_guide_btn_y[1] = by;
        nga_guide_btn_w[1] = bw1;
        nga_guide_btn_h[1] = bh;
        gles_ui_rect(nga_guide_btn_x[1], by, bw1, bh, 46, 170, 92, 250);
        const char *b1 = "START PLAYING";
        nga_draw_text(nga_guide_btn_x[1] + (bw1 - (float)strlen(b1) * 6.0f * bs) * 0.5f,
                      by + (bh - 7.0f * bs) * 0.5f, bs, b1, 255, 255, 255);
        gles_ui_flush();

        /* Draw large, clear gesture reference images filling the left half of each box */
        for (int i = 0; i < 4; i++) {
            float avail_w = box_w * 0.45f, avail_h = box_h * 0.90f;
            float iw = avail_w, ih = iw * (130.0f / 200.0f);
            if (ih > avail_h) { ih = avail_h; iw = ih * (200.0f / 130.0f); }
            float ix = box_x[i] + box_w * 0.02f + (avail_w - iw) * 0.5f;
            float iy = box_y[i] + (box_h - ih) * 0.5f;
            gles_ui_draw_ctrl_icon(3 + i, ix, iy, iw, ih, 1.0f);
        }
        return;
    }

    /* Title */
    float ts = fh * 0.0052f;
    if (ts < 1.8f) ts = 1.8f;
    const char *title = "CHOOSE CONTROLS";
    float tw = (float)strlen(title) * 6.0f * ts;
    nga_draw_text((fw - tw) * 0.5f, fh * 0.065f, ts, title, 255, 255, 255);

    /* 3 side-by-side cards: Center (DUAL ANALOG) is larger & highlighted as (RECOMMENDED) */
    float gap = fw * 0.025f;
    float side_w = fw * 0.275f;
    float mid_w  = fw * 0.330f;
    float total_w = side_w * 2.0f + mid_w + gap * 2.0f;
    float start_x = (fw - total_w) * 0.5f;

    float side_h = fh * 0.62f;
    float mid_h  = fh * 0.72f;
    float side_y = fh * 0.54f - side_h * 0.5f;
    float mid_y  = fh * 0.54f - mid_h * 0.5f;

    float cx[3] = { start_x, start_x + side_w + gap, start_x + side_w + gap + mid_w + gap };
    float cy[3] = { side_y,  mid_y,                  side_y };
    float cw[3] = { side_w,  mid_w,                  side_w };
    float ch[3] = { side_h,  mid_h,                  side_h };

    static const char *card_titles[3] = { "BOUNCE TOUCH", "DUAL ANALOG", "GYRO TILT" };
    static const char *card_sub1[3]   = { "TOUCH CONTROLS", "STICKS + BUTTONS", "TILT + TAP JUMP" };

    /* Pass 1: card backgrounds, borders, badges & text */
    for (int i = 0; i < 3; i++) {
        nga_picker_card_x[i] = cx[i];
        nga_picker_card_y[i] = cy[i];
        nga_picker_card_w[i] = cw[i];
        nga_picker_card_h[i] = ch[i];

        float b = (i == 1) ? 4.0f : 2.5f;
        if (i == 1) {
            gles_ui_rect(cx[i] - b, cy[i] - b, cw[i] + b * 2.0f, ch[i] + b * 2.0f, 255, 205, 65, 255);
            gles_ui_rect(cx[i], cy[i], cw[i], ch[i], 22, 42, 74, 245);
            float rh_bar = ch[i] * 0.115f;
            gles_ui_rect(cx[i], cy[i], cw[i], rh_bar, 255, 195, 45, 255);
            float bs = fh * 0.0029f;
            if (bs < 1.2f) bs = 1.2f;
            const char *badge = "(RECOMMENDED)";
            float bw = (float)strlen(badge) * 6.0f * bs;
            nga_draw_text(cx[i] + (cw[i] - bw) * 0.5f, cy[i] + (rh_bar - 7.0f * bs) * 0.5f, bs, badge, 20, 26, 38);
        } else {
            gles_ui_rect(cx[i] - b, cy[i] - b, cw[i] + b * 2.0f, ch[i] + b * 2.0f, 110, 155, 215, 220);
            gles_ui_rect(cx[i], cy[i], cw[i], ch[i], 18, 28, 48, 238);
        }

        float cs = fh * ((i == 1) ? 0.0038f : 0.0033f);
        if (cs < 1.3f) cs = 1.3f;
        float ttw = (float)strlen(card_titles[i]) * 6.0f * cs;
        nga_draw_text(cx[i] + (cw[i] - ttw) * 0.5f, cy[i] + ch[i] * 0.77f, cs, card_titles[i],
                      (i == 1) ? 255 : 230, (i == 1) ? 245 : 238, (i == 1) ? 180 : 250);

        float ss = fh * 0.0023f;
        if (ss < 1.0f) ss = 1.0f;
        float sw = (float)strlen(card_sub1[i]) * 6.0f * ss;
        nga_draw_text(cx[i] + (cw[i] - sw) * 0.5f, cy[i] + ch[i] * 0.88f, ss, card_sub1[i], 160, 205, 240);
    }

    const char *hint = "TAP A CARD TO START (CHANGE ANYTIME IN PORT SETTINGS)";
    float hs = fh * 0.0024f;
    if (hs < 1.0f) hs = 1.0f;
    float hw = (float)strlen(hint) * 6.0f * hs;
    nga_draw_text((fw - hw) * 0.5f, fh * 0.94f, hs, hint, 175, 205, 235);
    gles_ui_flush();

    /* Pass 2: draw colored hand-holding-phone illustrations centered inside each card */
    for (int i = 0; i < 3; i++) {
        float top_pad = (i == 1) ? (ch[i] * 0.14f) : (ch[i] * 0.06f);
        float avail_w = cw[i] * 0.88f;
        float avail_h = ch[i] * ((i == 1) ? 0.58f : 0.64f);
        float iw = avail_w;
        float ih = iw * (176.0f / 256.0f);
        if (ih > avail_h) { ih = avail_h; iw = ih * (256.0f / 176.0f); }
        float ix = cx[i] + (cw[i] - iw) * 0.5f;
        float iy = cy[i] + top_pad + (avail_h - ih) * 0.5f;
        gles_ui_draw_ctrl_icon(i, ix, iy, iw, ih, 1.0f);
    }
}
#endif

#ifdef __vita__
#include <psp2/display.h>
static uint32_t pace_last_vblank;
static int pace_locked;
static void pace_before_swap(void) {
    if (nga_fps_mode != 0 || !nga_realtime_clock()) {
        pace_locked = 0;
        return;
    }
    int v = sceDisplayGetVcount();
    if (v < 0) { pace_locked = 0; return; }
    /* Wait only for remaining refreshes, never accumulate missed deadlines. */
    if (pace_locked) {
        for (int i=0; i<2 && (uint32_t)v-pace_last_vblank < 2u; ++i) {
            if (sceDisplayWaitVblankStart()<0 || (v=sceDisplayGetVcount())<0) {
                pace_locked=0;
                return;
            }
        }
    }
    pace_last_vblank=(uint32_t)v;
    pace_locked=1;
}
#endif

static void nga_present(Context *ctx) {
    if (!hle_framebuffer) return;
    /* Repair legacy settings.sav where both Jump (keys[5]) and Change Form (keys[6])
       were saved as 0x50 (GameA) due to uninitialized hle_sys+0x2C/+0x3C. */
    {
        uint32_t settings = nga_get_settings_ptr();
        if (settings) {
            uint32_t kptr = guest_read32(settings + 0x6Cu);
            if (kptr >= HEAP_BASE && kptr < HEAP_BASE + HEAP_SIZE - 16u) {
                uint16_t k5 = host_read16(ctx, kptr + 10u);
                uint16_t k6 = host_read16(ctx, kptr + 12u);
                if (k5 != 0x50u || k6 != 0x51u) {
                    static const uint32_t offs[4] = { 0x1Cu, 0x30u, 0x44u, 0x58u };
                    for (int oi = 0; oi < 4; oi++) {
                        host_write16(ctx, settings + offs[oi] + 10u, 0x50u);
                        host_write16(ctx, settings + offs[oi] + 12u, 0x51u);
                    }
                    host_write16(ctx, kptr + 10u, 0x50u);
                    host_write16(ctx, kptr + 12u, 0x51u);
                }
            }
        }
    }
    /* Lock Health/Lives to whatever the current number is when enabled (runs every
       frame in both 3D GLES and 2D modes). Guards pending 0x16 death events so
       locking at 1 life never triggers Game Over. */
    nga_guard_lock_lives_event();
    nga_ensure_window();
    nga_poll_events(ctx);
#ifdef __ANDROID__
    nga_update_gyro_movement();
#endif
    nga_touch_apply_masks(ctx);
    if (nga_window_failed || !nga_window || !gles_ready) return;
    nga_last_present = SDL_GetTicks();

    gles_death_scene_active = (nga_death_scene_frame > 0u && nga_frame_count <= nga_death_scene_frame + 2u);
    gles_bg_zoom_cover = nga_is_bg_zoom_scene();
    gles_composite_to_screen(ctx, nga_window, hle_framebuffer, nga_fb_w, nga_fb_h, 1);
#ifdef __ANDROID__
    nga_draw_touch_hud();
#endif

#ifdef NGA_NGAGE
    if (nga_map_notice_until) {
        if (nga_monotonic_ns() < nga_map_notice_until && gles_bg_zoom_cover == 1) {
            int w, h;
            SDL_GetWindowSizeInPixels(nga_window, &w, &h);
            float scale = w / 320.f;
            const char *title = NGA_LABEL("SKYBEAN 2 UNAVAILABLE", "ВТОРОЙ УРОВЕНЬ НЕДОСТУПЕН");
            const char *reason = NGA_LABEL("LEVEL DATA ERROR", "ОШИБКА ДАННЫХ УРОВНЯ");
            gles_ui_begin(w, h);
            gles_ui_rect(w*.1f, h*.16f, w*.8f, 32*scale, 8, 23, 45, 235);
            nga_draw_text((w-NGA_CELLS(title)*6*scale)/2, h*.16f+6*scale, scale, title, 255, 222, 100);
            nga_draw_text((w-NGA_CELLS(reason)*6*scale)/2, h*.16f+19*scale, scale, reason, 224, 246, 255);
            gles_ui_flush();
        } else nga_map_notice_until = 0;
    }
#endif

    /* Optional automated GLES frame dump for verification (NGA_GLES_DUMP_FROM/SEQ). */
    const char *df = getenv("NGA_GLES_DUMP_FROM");
    if (df) {
        static int gtick = 0, gdumped = 0;
        gtick++;
        int from = atoi(df);
        const char *ds = getenv("NGA_GLES_DUMP_SEQ");
        int step = ds ? atoi(ds) : 40;
        if (step < 1) step = 1;
        if (gtick >= from && ((gtick - from) % step) == 0 && gdumped < 10) {
            char path[64];
            nga_mkdir_one("tmp/fb-seq");
            snprintf(path, sizeof(path), "tmp/fb-seq/gles-%05d.png", ++gdumped);
            dump_gles_screen_png(nga_window, path);
        }
    }

#ifdef __ANDROID__
    if (!nga_touch_mode_chosen && !nga_ctrl_picker_open && !nga_menu_open && nga_in_gameplay()) {
        if (++nga_gameplay_frames_seen >= 6) {
            nga_ctrl_picker_open = 1;
        }
    }
    if (nga_ctrl_picker_open) {
        if (nga_sdl_audio) SDL_PauseAudioStreamDevice(nga_sdl_audio);
        uint64_t pause_t0 = nga_monotonic_ns();
        while (nga_ctrl_picker_open) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) {
                    nga_clean_exit = 1;
                    exit(0);
                }
                if (ev.type == SDL_EVENT_FINGER_DOWN) {
                    int rw = 480, rh = 640;
                    SDL_GetWindowSizeInPixels(nga_window, &rw, &rh);
                    float px = ev.tfinger.x * (float)rw, py = ev.tfinger.y * (float)rh;
                    if (nga_ctrl_picker_guide) {
                        if (px >= nga_guide_btn_x[0] && px <= nga_guide_btn_x[0] + nga_guide_btn_w[0] &&
                            py >= nga_guide_btn_y[0] && py <= nga_guide_btn_y[0] + nga_guide_btn_h[0]) {
                            nga_ctrl_picker_guide = 0; /* BACK to 3-card picker */
                        } else if (px >= nga_guide_btn_x[1] && px <= nga_guide_btn_x[1] + nga_guide_btn_w[1] &&
                                   py >= nga_guide_btn_y[1] && py <= nga_guide_btn_y[1] + nga_guide_btn_h[1]) {
                            nga_touch_mode = 0;
                            nga_touch_mode_chosen = 1;
                            nga_gyro_calibrated = 0;
                            nga_port_settings_save();
                            nga_ctrl_picker_guide = 0;
                            nga_ctrl_picker_open = 0;
                        }
                    } else {
                        for (int ci = 0; ci < 3; ci++) {
                            if (px >= nga_picker_card_x[ci] && px <= nga_picker_card_x[ci] + nga_picker_card_w[ci] &&
                                py >= nga_picker_card_y[ci] && py <= nga_picker_card_y[ci] + nga_picker_card_h[ci]) {
                                if (ci == 0) {
                                    nga_ctrl_picker_guide = 1; /* Show Bounce Touch Controls guide first */
                                } else {
                                    nga_touch_mode = ci;
                                    nga_touch_mode_chosen = 1;
                                    nga_gyro_calibrated = 0;
                                    nga_port_settings_save();
                                    nga_ctrl_picker_open = 0;
                                }
                                break;
                            }
                        }
                    }
                } else if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                    nga_last_input_is_gamepad = 1;
                    nga_touch_hud_hidden = 1;
                    nga_touch_mode = 1;
                    nga_touch_mode_chosen = 1;
                    nga_port_settings_save();
                    nga_ctrl_picker_open = 0;
                }
            }
            gles_composite_to_screen(ctx, nga_window, hle_framebuffer, nga_fb_w, nga_fb_h, 0);
            nga_draw_ctrl_picker();
            SDL_GL_SwapWindow(nga_window);
            SDL_Delay(16);
        }
        uint64_t paused = nga_monotonic_ns() - pause_t0;
#ifdef __vita__
        pace_locked=0;
#endif
        if (nga_next_tick_ns) nga_next_tick_ns += paused;
        if (nga_sdl_audio && !nga_audio_muted && nga_audio_playing) SDL_ResumeAudioStreamDevice(nga_sdl_audio);
    }
#endif

    if (nga_menu_open) {
#ifdef __vita__
        /* The overlay consumes release events. Clear all held inputs on entry. */
        memset(nga_fingers, 0, sizeof(nga_fingers));
        nga_touch_recompute_gameplay();
        nga_touch_apply_masks(ctx);
        nga_touch_pulse_until_ns = nga_touch_jump_until_ns = 0;
        nga_touch_pulse_bit = 0;
        nga_gp_stick_mask = gp_lstick_mask = gp_rstick_mask = 0;
        for (uint32_t bit = 1; bit; bit <<= 1) {
            if (vita_held_keys & bit) nga_send_key(ctx, bit, 0);
        }
        vita_held_keys = nga_suppressed_keys = 0;
        gles_memory_snapshot("select-open");
        uint64_t mem_tick = nga_monotonic_ns();
#endif
        if (nga_sdl_audio) SDL_PauseAudioStreamDevice(nga_sdl_audio);
        uint64_t pause_t0 = nga_monotonic_ns();
        while (nga_menu_open) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) {
            fprintf(stderr, "sdl: window closed, stopping\n");
            nga_logf("SDL_EVENT_QUIT in nga_poll_events (normal window close)");
            nga_clean_exit = 1;
            exit(0);
        }
                if (ev.type == SDL_EVENT_WINDOW_RESIZED || ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                    nga_pending_resize = 1;
                    continue;
                }
                if (ev.type == SDL_EVENT_FINGER_DOWN) {
                    int rw = 480, rh = 640;
                    SDL_GetWindowSizeInPixels(nga_window, &rw, &rh);
                    nga_menu_handle_pointer(ctx, ev.tfinger.x * (float)rw, ev.tfinger.y * (float)rh);
                    continue;
                }
                if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT &&
                    ev.button.which != SDL_TOUCH_MOUSEID) {
                    int ww = 480, wh = 640, rw = 480, rh = 640;
                    SDL_GetWindowSize(nga_window, &ww, &wh);
                    SDL_GetWindowSizeInPixels(nga_window, &rw, &rh);
                    float sx = (ww > 0) ? ((float)rw / (float)ww) : 1.0f;
                    float sy = (wh > 0) ? ((float)rh / (float)wh) : 1.0f;
                    nga_menu_handle_pointer(ctx, ev.button.x * sx, ev.button.y * sy);
                    continue;
                }
                if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                    SDL_Scancode sc = ev.key.scancode;
                    if (nga_menu_rebind_idx >= 0) {
                        if (sc != SDL_SCANCODE_ESCAPE && sc != SDL_SCANCODE_AC_BACK && sc != SDL_SCANCODE_TAB) {
                            nga_kb_bind[nga_menu_rebind_idx] = (int)sc;
                            nga_port_settings_save();
                        }
                        nga_menu_rebind_idx = -1;
                        continue;
                    }
                    int nrows = nga_menu_row_count();
                    if (sc == SDL_SCANCODE_TAB || sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_AC_BACK) {
                        nga_menu_open = 0;
                    } else if (sc == SDL_SCANCODE_Q) {
                        nga_menu_switch_tab(nga_menu_tab - 1);
                    } else if (sc == SDL_SCANCODE_E) {
                        nga_menu_switch_tab(nga_menu_tab + 1);
                    } else if (sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_W) {
                        nga_menu_cursor = (nga_menu_cursor + nrows - 1) % nrows;
                    } else if (sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_S) {
                        nga_menu_cursor = (nga_menu_cursor + 1) % nrows;
                    } else if (sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_A) {
                        nga_menu_adjust(ctx, -1);
                    } else if (sc == SDL_SCANCODE_RIGHT || sc == SDL_SCANCODE_D || sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) {
                        nga_menu_adjust(ctx, 1);
                    }
                } else if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                    uint8_t btn = ev.gbutton.button;
                    if (nga_menu_rebind_idx >= 0) {
                        if (btn != SDL_GAMEPAD_BUTTON_BACK) {
                            nga_gp_bind[nga_menu_rebind_idx] = (int)btn;
                            nga_port_settings_save();
                        }
                        nga_menu_rebind_idx = -1;
                        continue;
                    }
                    int nrows = nga_menu_row_count();
                    if (btn == SDL_GAMEPAD_BUTTON_BACK || btn == SDL_GAMEPAD_BUTTON_EAST) {
                        nga_menu_open = 0;
                    } else if (btn == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) {
                        nga_menu_switch_tab(nga_menu_tab - 1);
                    } else if (btn == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) {
                        nga_menu_switch_tab(nga_menu_tab + 1);
                    } else if (btn == SDL_GAMEPAD_BUTTON_DPAD_UP) {
                        nga_menu_cursor = (nga_menu_cursor + nrows - 1) % nrows;
                    } else if (btn == SDL_GAMEPAD_BUTTON_DPAD_DOWN) {
                        nga_menu_cursor = (nga_menu_cursor + 1) % nrows;
                    } else if (btn == SDL_GAMEPAD_BUTTON_DPAD_LEFT) {
                        nga_menu_adjust(ctx, -1);
                    } else if (btn == SDL_GAMEPAD_BUTTON_DPAD_RIGHT || btn == SDL_GAMEPAD_BUTTON_SOUTH) {
                        nga_menu_adjust(ctx, 1);
                    }
                }
            }
            gles_composite_to_screen(ctx, nga_window, hle_framebuffer, nga_fb_w, nga_fb_h, 0);
#ifdef __vita__
            uint64_t mem_now = nga_monotonic_ns();
            if (mem_now - mem_tick >= 1000000000ull) {
                gles_memory_snapshot("select");
                mem_tick = mem_now;
            }
#endif
            nga_draw_overlay();
            SDL_GL_SwapWindow(nga_window);
            if (nga_fps_mode != 3) SDL_Delay(16);
        }
#ifdef __vita__
        gles_memory_snapshot("select-close");
#endif
#ifdef __vita__
        pace_locked=0;
#endif
        nga_pause_offset_ns += nga_monotonic_ns() - pause_t0;
        nga_next_tick_ns = 0;
        if (nga_sdl_audio && nga_audio_playing && !nga_audio_muted) SDL_ResumeAudioStreamDevice(nga_sdl_audio);
    }

#ifdef __vita__
    pace_before_swap();
#endif
    SDL_GL_SwapWindow(nga_window);

    {
        static int last_ww = 0, last_wh = 0;
        int cww = 0, cwh = 0;
        SDL_GetWindowSizeInPixels(nga_window, &cww, &cwh);
        if (cww >= 64 && cwh >= 64 && (cww != last_ww || cwh != last_wh)) {
            last_ww = cww;
            last_wh = cwh;
            nga_pending_resize = 1;
        }
    }
    if (nga_pending_resize) {
        nga_pending_resize = 0;
        nga_sync_window_size();
    }
#ifndef __vita__
    if (nga_realtime_clock()) {
        static uint64_t fps_t0 = 0;
        static uint32_t fps_frames = 0;
        uint64_t wall_ns = nga_monotonic_ns();
        uint64_t now_ns = wall_ns - nga_pause_offset_ns;
        if (!fps_t0) fps_t0 = now_ns;
        else {
            fps_frames++;
        }
        uint64_t dt_ns = now_ns - fps_t0;
        if (dt_ns >= 2000000000ull) {
            double fps = (double)fps_frames * 1e9 / (double)dt_ns;
            char title[128];
            snprintf(title, sizeof(title), "Bounce Boing Touch Voyage [%s] - %.0f FPS",
                     gles_enabled ? gles_renderer_short : "CPU", fps);
            SDL_SetWindowTitle(nga_window, title);
            static uint64_t hb_last = 0;
            if (!hb_last || now_ns - hb_last >= 2000000000ull) {
                hb_last = now_ns;
                Harness *h = (Harness *)ctx->user;
                nga_logf("heartbeat: fps=%.1f frames=%llu last_dt=%.4f heap=0x%X/0x%X hle=%d audio=%d",
                         fps, (unsigned long long)nga_frame_count, nga_last_dt,
                         h ? h->heap_next : 0u, HEAP_SIZE, h ? h->hle_count : 0, nga_audio_playing);
            }
            fps_t0 = now_ns;
            fps_frames = 0;
        }
    }
#endif
    gles_frame_tris = 0;
    gles_sentinel_active = 0;
    gles_2d_sprite_count = 0;
}

static void nga_pump(Context *ctx) {
    nga_ensure_window();
    nga_poll_events(ctx);
}

static int nga_any_lookup_trace(void) {
    static int inited = 0, any = 0;
    if (!inited) {
        inited = 1;
        any = getenv("HLE_UNWIND_TRACE2") || getenv("NGA_NR_MATRIX_TRACE") ||
              getenv("NGA_MENU_TRACE") || getenv("NGA_EVENT_TRACE") ||
              getenv("NGA_CAM_TRACE") || getenv("NGA_RETLOG") ||
              getenv("HLE_FN_TRACE") || getenv("HLE_THROW_TRACE") ||
              getenv("HLE_CALLER_TRACE") || getenv("HLE_BLIT_TRACE") ||
              getenv("HLE_TICK_TRACE") || getenv("HLE_LOOP_TRACE") ||
              getenv("HLE_VCALL_TRACE") || getenv("HLE_LOAD_TRACE") ||
              getenv("NGA_DUMP_FB") || getenv("NGA_DUMP_SEQ") ||
              getenv("NGA_NR_TRACE") || getenv("HLE_UNWIND_TRACE");
    }
    return any;
}

static void hle_ret_lr(Context *ctx) {
    ctx->r[15] = ctx->r[14] & ~1u;
    ctx->thumb = (uint8_t)(ctx->r[14] & 1u);
}
static void hle_vfunc_000D2900(Context *ctx) {
    uint32_t arr = guest_read32(ctx->r[0] + 0x68u);
    ctx->r[0] = guest_read32(arr + ctx->r[1] * 4u);
    hle_ret_lr(ctx);
}
static void hle_vfunc_000D290C(Context *ctx) {
    ctx->r[0] = guest_read32(ctx->r[0] + 0x6Cu);
    hle_ret_lr(ctx);
}
static void hle_vfunc_000D2914(Context *ctx) {
    ctx->r[0] = 0;
    hle_ret_lr(ctx);
}
static void hle_vfunc_000D291C(Context *ctx) {
    uint32_t p = guest_read32(ctx->r[0] + 0x9Cu);
    p = guest_read32(p + 0x3Cu);
    if (p) p = guest_read32(p + 0x3Cu);
    ctx->r[0] = (p != 0) ? 1u : 0u;
    hle_ret_lr(ctx);
}

/* =========================================================================
 * Pre-resolved fast-path import handlers + L1-friendly host_lookup cache.
 * Eliminates per-call getenv(), strcmp() chains, and L2-thrashing hash probes
 * for hot soft-float, integer division, math, memory, and guest code dispatch.
 * ========================================================================= */
#define NGA_FAST_CACHE_BITS 12u
#define NGA_FAST_CACHE_SIZE (1u << NGA_FAST_CACHE_BITS)
#define NGA_FAST_CACHE_MASK (NGA_FAST_CACHE_SIZE - 1u)
typedef struct {
    uint32_t addr;
    Code code;
} NgaFastCacheEntry;
static NgaFastCacheEntry nga_fast_cache[NGA_FAST_CACHE_SIZE];
static unsigned nga_pump_counter;

static void nga_fast_cache_flush(void) {
    memset(nga_fast_cache, 0, sizeof(nga_fast_cache));
}

static inline uint32_t nga_fast_cache_idx(uint32_t address) {
    return ((address >> 1) ^ (address >> 12) ^ (address >> 16)) & NGA_FAST_CACHE_MASK;
}

static inline void nga_fast_cache_put(uint32_t address, Code code) {
    if (!address || !code) return;
    uint32_t ci = nga_fast_cache_idx(address);
    nga_fast_cache[ci].addr = address;
    nga_fast_cache[ci].code = code;
}

static int nga_is_hooked_addr(uint32_t aligned) {
    switch (aligned) {
    case 0x000092D8u: case 0x000092F4u:
    case 0x00019C6Cu: case 0x0001AC98u: case 0x00024640u:
    case 0x000286C0u: case 0x0002ECE8u: case 0x000300FCu:
    case 0x00035F74u: case 0x0003B8A4u: case 0x0003E168u: case 0x00046A40u:
    case 0x00048E20u: case 0x0004F8DCu: case 0x00050D80u: case 0x000555BCu:
    case 0x000560C0u: case 0x0007A514u: case 0x0007B0E8u:
    case 0x0009B680u: case 0x0009B88Cu: case 0x0009B900u:
    case 0x000BC2F0u: case 0x000CE418u: case 0x000D2800u:
    case 0x000D293Cu:
        return 1;
    default:
        return gles_is_nr_tri_fn(aligned);
    }
}

static void fast_imp_nop(Context *ctx) { import_return(ctx); }
static void fast_imp_ret0(Context *ctx) { ctx->r[0] = 0; import_return(ctx); }
static void fast_imp_fadd(Context *ctx) {
    union { float f; uint32_t u; } a, b;
    a.u = ctx->r[0]; b.u = ctx->r[1];
    a.f = a.f + b.f;
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_fsub(Context *ctx) {
    union { float f; uint32_t u; } a, b;
    a.u = ctx->r[0]; b.u = ctx->r[1];
    a.f = a.f - b.f;
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_frsub(Context *ctx) {
    union { float f; uint32_t u; } a, b;
    a.u = ctx->r[0]; b.u = ctx->r[1];
    a.f = b.f - a.f;
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_fmul(Context *ctx) {
    union { float f; uint32_t u; } a, b;
    a.u = ctx->r[0]; b.u = ctx->r[1];
    a.f = a.f * b.f;
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_fdiv(Context *ctx) {
    union { float f; uint32_t u; } a, b;
    a.u = ctx->r[0]; b.u = ctx->r[1];
    a.f = (b.f != 0.0f) ? (a.f / b.f) : 0.0f;
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_fcmp(Context *ctx) {
    union { float f; uint32_t u; } a, b;
    a.u = ctx->r[0]; b.u = ctx->r[1];
    if (UNLIKELY(isnan(a.f) || isnan(b.f))) {
        ctx->n = 0; ctx->z = 0; ctx->c = 1; ctx->v = 1;
    } else {
        ctx->n = (a.f < b.f) ? 1 : 0;
        ctx->z = (a.f == b.f) ? 1 : 0;
        ctx->c = (a.f >= b.f) ? 1 : 0;
        ctx->v = 0;
    }
    import_return(ctx);
}
static void fast_imp_frcmp(Context *ctx) {
    union { float f; uint32_t u; } a, b;
    a.u = ctx->r[1]; b.u = ctx->r[0];
    if (UNLIKELY(isnan(a.f) || isnan(b.f))) {
        ctx->n = 0; ctx->z = 0; ctx->c = 1; ctx->v = 1;
    } else {
        ctx->n = (a.f < b.f) ? 1 : 0;
        ctx->z = (a.f == b.f) ? 1 : 0;
        ctx->c = (a.f >= b.f) ? 1 : 0;
        ctx->v = 0;
    }
    import_return(ctx);
}
static void fast_imp_dfp25(Context *ctx) {
    if (UNLIKELY(ctx->r[14] == 0x0003DB3Cu || ctx->r[14] == 0x0007B504u)) {
        static const ImportInfo dfp25_info = { 0, "dfpaeabi", 25, NULL };
        hle_import(ctx, &dfp25_info);
        import_return(ctx);
        return;
    }
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0];
    ctx->r[0] = (uint32_t)(int32_t)a.f;
    import_return(ctx);
}
static void fast_imp_f2uiz(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0];
    ctx->r[0] = (a.f >= 0.0f) ? (uint32_t)a.f : 0u;
    import_return(ctx);
}
static void fast_imp_i2f(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.f = (float)(int32_t)ctx->r[0];
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_ui2f(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.f = (float)(uint32_t)ctx->r[0];
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_l2f(Context *ctx) {
    union { float f; uint32_t u; } a;
    int64_t v = (int64_t)(((uint64_t)ctx->r[1] << 32) | ctx->r[0]);
    a.f = (float)v;
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_f2d(Context *ctx) {
    union { float f; uint32_t u; } a;
    union { double d; uint64_t u; } r;
    a.u = ctx->r[0];
    r.d = (double)a.f;
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_d2f(Context *ctx) {
    union { double d; uint64_t u; } x;
    union { float f; uint32_t u; } a;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    a.f = (float)x.d;
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_d2iz(Context *ctx) {
    union { double d; uint64_t u; } x;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    ctx->r[0] = (uint32_t)(int32_t)x.d;
    import_return(ctx);
}
static void fast_imp_i2d(Context *ctx) {
    union { double d; uint64_t u; } r;
    r.d = (double)(int32_t)ctx->r[0];
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_ui2d(Context *ctx) {
    union { double d; uint64_t u; } r;
    r.d = (double)ctx->r[0];
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_dadd(Context *ctx) {
    union { double d; uint64_t u; } x, y, r;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
    r.d = x.d + y.d;
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_dmul(Context *ctx) {
    union { double d; uint64_t u; } x, y, r;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
    r.d = x.d * y.d;
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_dcmpeq(Context *ctx) {
    union { double d; uint64_t u; } x, y;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
    ctx->n = (x.d < y.d) ? 1 : 0;
    ctx->z = (x.d == y.d) ? 1 : 0;
    ctx->c = (x.d >= y.d) ? 1 : 0;
    import_return(ctx);
}
static void fast_imp_dcmp(Context *ctx) {
    union { double d; uint64_t u; } x, y;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
    if (UNLIKELY(isnan(x.d) || isnan(y.d))) {
        ctx->n = 0; ctx->z = 0; ctx->c = 1; ctx->v = 1;
    } else {
        ctx->n = (x.d < y.d) ? 1 : 0;
        ctx->z = (x.d == y.d) ? 1 : 0;
        ctx->c = (x.d >= y.d) ? 1 : 0;
        ctx->v = 0;
    }
    import_return(ctx);
}
static void fast_imp_drcmp(Context *ctx) {
    union { double d; uint64_t u; } x, y;
    x.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
    y.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    if (UNLIKELY(isnan(x.d) || isnan(y.d))) {
        ctx->n = 0; ctx->z = 0; ctx->c = 1; ctx->v = 1;
    } else {
        ctx->n = (x.d < y.d) ? 1 : 0;
        ctx->z = (x.d == y.d) ? 1 : 0;
        ctx->c = (x.d >= y.d) ? 1 : 0;
        ctx->v = 0;
    }
    import_return(ctx);
}
static void fast_imp_runtime10(Context *ctx) {
    if (UNLIKELY(ctx->r[0] < 0x10000000u && ctx->r[1] >= 0x10000000u && ctx->r[1] < 0x30000000u)) {
        hle_factory(ctx);
    } else {
        union { float f; uint32_t u; } a;
        a.u = ctx->r[0];
        ctx->r[0] = (uint32_t)(int32_t)a.f;
    }
    import_return(ctx);
}
static void fast_imp_runtime11(Context *ctx) {
    if (nga_realtime_clock()) {
        if (UNLIKELY(!nga_floor_patched)) {
            nga_floor_patched = 1;
            if (guest_read32(0x00059EECu) == 33333u) guest_write32(0x00059EECu, 500u);
        }
        if (ctx->r[14] == 0x00059D98u) SDL_DelayNS(200000ull);
        hle_time_us = nga_guest_time_us();
    } else {
        hle_time_us += 16667;
    }
    ctx->r[0] = (uint32_t)hle_time_us;
    ctx->r[1] = (uint32_t)(hle_time_us >> 32);
    import_return(ctx);
}
static void fast_imp_alloc(Context *ctx) {
    ctx->r[0] = hle_alloc((Harness *)ctx->user, ctx->r[0]);
    import_return(ctx);
}
static void fast_imp_idivmod(Context *ctx) {
    int32_t num = (int32_t)ctx->r[0], den = (int32_t)ctx->r[1];
    int32_t q = 0, r = 0;
    if (LIKELY(den != 0)) {
        if (UNLIKELY(num == INT32_MIN && den == -1)) { q = INT32_MIN; r = 0; }
        else { q = num / den; r = num % den; }
    }
    ctx->r[0] = (uint32_t)q;
    ctx->r[1] = (uint32_t)r;
    import_return(ctx);
}
static void fast_imp_uidivmod(Context *ctx) {
    uint32_t num = ctx->r[0], den = ctx->r[1];
    ctx->r[0] = LIKELY(den != 0) ? (num / den) : 0u;
    ctx->r[1] = LIKELY(den != 0) ? (num % den) : 0u;
    import_return(ctx);
}
static void fast_imp_ldivmod(Context *ctx) {
    int64_t num = (int64_t)(((uint64_t)ctx->r[1] << 32) | ctx->r[0]);
    int64_t den = (int64_t)(((uint64_t)ctx->r[3] << 32) | ctx->r[2]);
    int64_t q = 0, r = 0;
    if (LIKELY(den != 0)) {
        if (UNLIKELY(num == INT64_MIN && den == -1)) { q = INT64_MIN; r = 0; }
        else { q = num / den; r = num % den; }
    }
    ctx->r[0] = (uint32_t)(uint64_t)q; ctx->r[1] = (uint32_t)((uint64_t)q >> 32);
    ctx->r[2] = (uint32_t)(uint64_t)r; ctx->r[3] = (uint32_t)((uint64_t)r >> 32);
    import_return(ctx);
}
static void fast_imp_memclr(Context *ctx) {
    uint32_t dst = ctx->r[0], count = ctx->r[1];
    while (count > 0) {
        uint32_t doff = dst & (PAGE_SIZE - 1u);
        uint32_t chunk = PAGE_SIZE - doff;
        if (chunk > count) chunk = count;
        memset(page_for(dst, 1) + doff, 0, chunk);
        dst += chunk; count -= chunk;
    }
    import_return(ctx);
}
static void fast_imp_memcpy(Context *ctx) {
    uint32_t dst = ctx->r[0], src = ctx->r[1], count = ctx->r[2];
    while (count > 0) {
        uint32_t doff = dst & (PAGE_SIZE - 1u), soff = src & (PAGE_SIZE - 1u);
        uint32_t chunk = PAGE_SIZE - (doff > soff ? doff : soff);
        if (chunk > count) chunk = count;
        memmove(page_for(dst, 1) + doff, page_for(src, 0) + soff, chunk);
        dst += chunk; src += chunk; count -= chunk;
    }
    import_return(ctx);
}
static void fast_imp_memmove(Context *ctx) {
    uint32_t dst = ctx->r[0], src = ctx->r[1], count = ctx->r[2];
    if (src < dst && src + count > dst) {
        for (uint32_t i = count; i-- > 0;) host_write8(ctx, dst + i, host_read8(ctx, src + i));
    } else {
        while (count > 0) {
            uint32_t doff = dst & (PAGE_SIZE - 1u), soff = src & (PAGE_SIZE - 1u);
            uint32_t chunk = PAGE_SIZE - (doff > soff ? doff : soff);
            if (chunk > count) chunk = count;
            memmove(page_for(dst, 1) + doff, page_for(src, 0) + soff, chunk);
            dst += chunk; src += chunk; count -= chunk;
        }
    }
    import_return(ctx);
}
static void fast_imp_memset_fill(Context *ctx) {
    if (gles_ready && gles_enabled && ctx->r[14] == 0x0007B174u) {
        import_return(ctx);
        return;
    }
    uint32_t dst = ctx->r[0], count = ctx->r[1];
    uint8_t value = (uint8_t)ctx->r[2];
    while (count > 0) {
        uint32_t doff = dst & (PAGE_SIZE - 1u);
        uint32_t chunk = PAGE_SIZE - doff;
        if (chunk > count) chunk = count;
        memset(page_for(dst, 1) + doff, value, chunk);
        dst += chunk; count -= chunk;
    }
    import_return(ctx);
}
static void fast_imp_floorf(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0]; a.f = floorf(a.f); ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_strlen(Context *ctx) {
    uint32_t address = ctx->r[0];
    for (;;) {
        uint32_t off = address & (PAGE_SIZE - 1u);
        const uint8_t *p = page_for(address, 0) + off;
        const uint8_t *end = memchr(p, 0, PAGE_SIZE - off);
        if (end) {
            ctx->r[0] = address - ctx->r[0] + (uint32_t)(end - p);
            import_return(ctx);
            return;
        }
        address += PAGE_SIZE - off;
    }
}

static void fast_imp_tanf(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0]; a.f = tanf(a.f); ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_atanf(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0]; a.f = atanf(a.f); ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_acosf(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0]; a.f = acosf(a.f); ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_atan2(Context *ctx) {
    union { double d; uint64_t u; } x, y, r;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
    r.d = atan2(x.d, y.d);
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_atan2f(Context *ctx) {
    union { float f; uint32_t u; } a, b, out;
    a.u = ctx->r[0]; b.u = ctx->r[1];
    out.f = atan2f(a.f, b.f);
    ctx->r[0] = out.u;
    import_return(ctx);
}
static void fast_imp_cosf(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0]; a.f = cosf(a.f); ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_fabsf(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0]; a.f = fabsf(a.f); ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_fabs(Context *ctx) {
    union { double d; uint64_t u; } x, r;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    r.d = fabs(x.d);
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_fmod(Context *ctx) {
    union { double d; uint64_t u; } x, y, r;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
    r.d = y.d != 0.0 ? fmod(x.d, y.d) : 0.0;
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_fmodf(Context *ctx) {
    union { float f; uint32_t u; } a, b;
    a.u = ctx->r[0]; b.u = ctx->r[1];
    a.f = b.f != 0.0f ? fmodf(a.f, b.f) : 0.0f;
    ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_pow(Context *ctx) {
    union { double d; uint64_t u; } x, y, r;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    y.u = ((uint64_t)ctx->r[3] << 32) | ctx->r[2];
    r.d = pow(x.d, y.d);
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_sin(Context *ctx) {
    union { double d; uint64_t u; } x, r;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    r.d = sin(x.d);
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_sinf(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0]; a.f = sinf(a.f); ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_sqrt(Context *ctx) {
    union { double d; uint64_t u; } x, r;
    x.u = ((uint64_t)ctx->r[1] << 32) | ctx->r[0];
    r.d = x.d >= 0.0 ? sqrt(x.d) : 0.0;
    ctx->r[0] = (uint32_t)r.u; ctx->r[1] = (uint32_t)(r.u >> 32);
    import_return(ctx);
}
static void fast_imp_sqrtf(Context *ctx) {
    union { float f; uint32_t u; } a;
    a.u = ctx->r[0]; a.f = sqrtf(a.f); ctx->r[0] = a.u;
    import_return(ctx);
}
static void fast_imp_rand(Context *ctx) {
    ctx->r[0] = (uint32_t)(rand() & 0x7fffffff);
    import_return(ctx);
}
static void fast_imp_toupper(Context *ctx) {
    int c = (int)(ctx->r[0] & 0xff);
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    ctx->r[0] = (uint32_t)c;
    import_return(ctx);
}

static void resolve_fast_import(ImportInfo *imp) {
    static int env_inited = 0, libm_tr = 0, tr_450 = 0, tr_986 = 0, tr_152 = 0;
    if (!env_inited) {
        env_inited = 1;
        libm_tr = getenv("HLE_LIBM_TRACE") != NULL;
        tr_450 = getenv("HLE_450_TRACE") != NULL;
        tr_986 = getenv("HLE_986_TRACE") != NULL;
        tr_152 = getenv("HLE_152_TRACE") != NULL;
    }
    imp->fast_code = NULL;
    const char *dll = imp->dll;
    uint32_t ord = imp->ordinal;
    if (!strcmp(dll, "dfpaeabi")) {
        switch (ord) {
        case 1:  imp->fast_code = fast_imp_dcmpeq; break;
        case 2:  imp->fast_code = fast_imp_dcmp; break;
        case 3:  imp->fast_code = fast_imp_drcmp; break;
        case 4:
        case 5:  imp->fast_code = fast_imp_fcmp; break;
        case 6:  imp->fast_code = fast_imp_frcmp; break;
        case 7:  imp->fast_code = fast_imp_d2f; break;
        case 8:  imp->fast_code = fast_imp_d2iz; break;
        case 12: imp->fast_code = fast_imp_dadd; break;
        case 20: imp->fast_code = fast_imp_dmul; break;
        case 24: imp->fast_code = fast_imp_f2d; break;
        case 25: imp->fast_code = fast_imp_dfp25; break;
        case 27: imp->fast_code = fast_imp_f2uiz; break;
        case 29: imp->fast_code = fast_imp_fadd; break;
        case 36: imp->fast_code = fast_imp_fdiv; break;
        case 37: imp->fast_code = fast_imp_fmul; break;
        case 39: imp->fast_code = fast_imp_frsub; break;
        case 40: imp->fast_code = fast_imp_fsub; break;
        case 41: imp->fast_code = fast_imp_i2d; break;
        case 42:
        case 46: imp->fast_code = fast_imp_i2f; break;
        case 48: imp->fast_code = fast_imp_l2f; break;
        default: break;
        }
    } else if (!strcmp(dll, "runtime")) {
        switch (ord) {
        case 9:  imp->fast_code = fast_imp_ret0; break;
        case 10: imp->fast_code = fast_imp_runtime10; break;
        case 11: imp->fast_code = fast_imp_runtime11; break;
        case 12: imp->fast_code = fast_imp_fadd; break;
        default: break;
        }
    } else if (!strcmp(dll, "ngiutil")) {
        switch (ord) {
        case 13: imp->fast_code = fast_imp_fdiv; break;
        case 14: imp->fast_code = fast_imp_fmul; break;
        case 17: imp->fast_code = fast_imp_frsub; break;
        default: break;
        }
    } else if (!strcmp(dll, "ArenaEnv")) {
        switch (ord) {
        case 1: imp->fast_code = fast_imp_fcmp; break;
        case 2: imp->fast_code = fast_imp_fsub; break;
        default: break;
        }
    } else if (!strcmp(dll, "drtaeabi")) {
        switch (ord) {
        case 135: imp->fast_code = fast_imp_idivmod; break;
        case 139:
        case 177: imp->fast_code = fast_imp_ldivmod; break;
        case 143: imp->fast_code = fast_imp_memclr; break;
        case 144: imp->fast_code = fast_imp_nop; break;
        case 146:
        case 147: imp->fast_code = fast_imp_memcpy; break;
        case 149: if (!tr_152) imp->fast_code = fast_imp_memmove; break;
        case 152: if (!tr_152) imp->fast_code = fast_imp_memset_fill; break;
        case 155: imp->fast_code = fast_imp_uidivmod; break;
        case 167: imp->fast_code = fast_imp_memmove; break;
        default: break;
        }
    } else if (!strcmp(dll, "drtrvct2_2")) {
        if (ord == 28) imp->fast_code = hle_switch8;
    } else if (!strcmp(dll, "libstdcpp")) {
        switch (ord) {
        case 450: if (!tr_450) imp->fast_code = fast_imp_i2d; break;
        case 453: imp->fast_code = fast_imp_i2f; break;
        case 986: if (!tr_986) imp->fast_code = fast_imp_ui2d; break;
        case 988: imp->fast_code = fast_imp_ui2f; break;
        case 990:
        case 992: imp->fast_code = fast_imp_alloc; break;
        default: break;
        }
    } else if (!strcmp(dll, "libm")) {
        switch (ord) {
        case 4:   if (!libm_tr) imp->fast_code = fast_imp_fabs; break;
        case 23:  imp->fast_code = fast_imp_acosf; break;
        case 31:  imp->fast_code = fast_imp_atan2; break;
        case 32:  imp->fast_code = fast_imp_atan2f; break;
        case 33:  imp->fast_code = fast_imp_atanf; break;
        case 44:  imp->fast_code = fast_imp_cosf; break;
        case 59:  imp->fast_code = fast_imp_fabsf; break;
        case 67:  imp->fast_code = fast_imp_floorf; break;
        case 75:  imp->fast_code = fast_imp_fmod; break;
        case 76:  imp->fast_code = fast_imp_fmodf; break;
        case 122: if (!libm_tr) imp->fast_code = fast_imp_pow; break;
        case 141: imp->fast_code = fast_imp_sin; break;
        case 142: imp->fast_code = fast_imp_sinf; break;
        case 145: imp->fast_code = fast_imp_sqrt; break;
        case 146: imp->fast_code = fast_imp_sqrtf; break;
        case 148: imp->fast_code = fast_imp_tanf; break;
        default: break;
        }
    } else if (!strcmp(dll, "libc")) {
        switch (ord) {
        case 72:  imp->fast_code = fast_imp_floorf; break;
        case 270: imp->fast_code = fast_imp_rand; break;
        case 361: imp->fast_code = fast_imp_strlen; break;
        case 397: imp->fast_code = fast_imp_tanf; break;
        case 402: imp->fast_code = fast_imp_toupper; break;
        default: break;
        }
    } else if (!strcmp(dll, "libpthread")) {
        if (ord == 1) imp->fast_code = fast_imp_ret0;
    }
}

static inline void bbv_sync_n3d(Context *ctx) {
    if (gles_ready && ctx->r[0] >= 0x20000000u && ctx->r[0] < 0x30000000u) {
        /* When GLES2 perspective-correct texturing is active, disable NRenderer's
           CPU affine-texture triangle subdivider (bit 0x20 of n3d+0x80) and record
           whether perspective projection (bit 0x40) is enabled. */
        static int n3d_had_subdiv = 0;
        gles_n3d_obj = ctx->r[0];
        uint32_t fl_addr = ctx->r[0] + 0x80u;
        uint32_t fl = guest_read32(fl_addr);
        gles_n3d_persp = (fl & 0x40u) != 0;
        if (fl & 0x20u) n3d_had_subdiv = 1;
        if (gles_enabled && gles_persp_fix) {
            if (fl & 0x20u) guest_write32(fl_addr, fl & ~0x20u);
        } else if (n3d_had_subdiv) {
            if (!(fl & 0x20u)) guest_write32(fl_addr, fl | 0x20u);
        }
    }
}

static Code host_lookup(Context *ctx, uint32_t address) {
    Harness *harness = (Harness *)ctx->user;
    static int fast_inited = 0, perf_tr = 0, nr_tr = 0, ev_tr = 0, lookup_tr = 0;
    static int throw_tr = 0, loopimp_tr = 0;
    if (UNLIKELY(!fast_inited)) {
        fast_inited = 1;
        perf_tr = getenv("NGA_PERF_TRACE") != NULL;
        nr_tr = getenv("NGA_NR_TRACE") != NULL;
        ev_tr = getenv("NGA_EVENT_TRACE") != NULL;
        lookup_tr = nga_any_lookup_trace();
        throw_tr = getenv("HLE_THROW_TRACE") != NULL;
        loopimp_tr = getenv("HLE_LOOPIMP_TRACE") != NULL;
    }
    int fast_ok = !lookup_tr && !perf_tr && !nr_tr && !throw_tr && !loopimp_tr &&
                  harness->hle && !harness->trace_imports && !harness->stop_on_import;

    if (UNLIKELY(ctx->r[14] == 0x000328F4u)) {
        /* Repurposed MI_MAIN_NGAGE (cmd=47) in Main Menu & Pause Menu -> open Port Settings overlay. */
        nga_menu_open = 1;
        ctx->r[0] = 0u;
        return hle_ret_lr;
    }
    if (LIKELY(fast_ok)) {
#ifdef __vita__
        /* These entries still need per-call N3D side effects, even on a cache hit. */
        if (address == 0x0009B900u || address == 0x0009B88Cu) {
            extern void f_0009B900(Context *);
            extern void f_0009B88C(Context *);
            bbv_sync_n3d(ctx);
            if (UNLIKELY((++nga_pump_counter & 65535u) == 0u)) nga_pump(ctx);
            return address == 0x0009B900u ? f_0009B900 : f_0009B88C;
        }
#endif
        uint32_t ci = nga_fast_cache_idx(address);
        NgaFastCacheEntry *ce = &nga_fast_cache[ci];
        if (LIKELY(ce->addr == address && ce->code != NULL)) {
            if (UNLIKELY((++nga_pump_counter & 65535u) == 0u)) nga_pump(ctx);
            return ce->code;
        }
    }

    uint32_t aligned = address & ~1u;
    if (UNLIKELY(!fast_ok) && aligned < STUB_BASE) {
        NgaPcTrace *pe = &nga_pc_ring[nga_pc_ring_idx++ & 63u];
        pe->pc = address;
        pe->lr = ctx->r[14];
        pe->r0 = ctx->r[0];
        pe->r1 = ctx->r[1];
    }
    if (LIKELY(fast_ok)) {
        if (aligned >= STUB_BASE && aligned < STUB_BASE + (uint32_t)harness->import_count * STUB_STRIDE) {
            int idx = (int)((aligned - STUB_BASE) / STUB_STRIDE);
            Code fc = harness->imports[idx].fast_code;
            if (LIKELY(fc != NULL)) {
                nga_fast_cache_put(address, fc);
                return fc;
            }
            harness->current_import = idx;
            return import_stub;
        }
        if (aligned >= HLE_CALL_BASE && aligned < HLE_CALL_BASE + HLE_MAX_CALLS * HLE_CALL_STRIDE) {
            hle_current = (int)((aligned - HLE_CALL_BASE) / HLE_CALL_STRIDE);
            return hle_callback;
        }
    }
    if (UNLIKELY(perf_tr)) {
        static uint64_t p_nr = 0, p_t0 = 0;
        static uint32_t p_ticks = 0;
        static double p_dt_sum = 0.0;
        if (aligned == 0x00083A68u) p_nr++;
        if (aligned == 0x1AC98u) {
            union { float f; uint32_t u; } dtu;
            dtu.u = ctx->r[1];
            p_dt_sum += (double)dtu.f;
        }
        if (aligned == 0x0003E168u) {
            p_ticks++;
            if (p_ticks == 1) fprintf(stderr, "PERF tick=1\n");
            if ((p_ticks % 25) == 0) {
                uint64_t now = nga_monotonic_ns() / 1000000ull;
                if (p_t0) fprintf(stderr, "PERF tick=%u ms_per_25=%llu (%.1f fps) sim_ms=%.1f (%.2fx) nr_calls=%llu\n",
                    p_ticks, (unsigned long long)(now - p_t0), (now > p_t0) ? 25000.0 / (now - p_t0) : 0.0,
                    p_dt_sum * 1000.0, (now > p_t0) ? (p_dt_sum * 1000.0) / (double)(now - p_t0) : 0.0,
                    (unsigned long long)p_nr);
                p_t0 = now;
                p_nr = 0;
                p_dt_sum = 0.0;
            }
        }
    }
    if (aligned == 0x1AC98u) {
        static int tk_inited = 0, tk_rep = 0; static uint32_t tk = 0, tgk = 0;
        if (!tk_inited) {
            tk_inited = 1;
            const char *e = getenv("NGA_TEST_KEY");
            if (e) tk = (uint32_t)strtoul(e, NULL, 0);
            const char *r = getenv("NGA_TEST_KEY_REPEAT");
            if (r && atoi(r) != 0) tk_rep = 1;
            const char *g = getenv("NGA_TEST_GAME_KEY");
            if (g) tgk = (uint32_t)strtoul(g, NULL, 0);
        }
        if (tk) {
            static int kt; kt++;
            int down = (kt == 300 || kt == 450 || kt == 600) || (tk_rep && kt >= 300 && (kt % 150) == 0);
            int up   = (kt == 302 || kt == 452 || kt == 602) || (tk_rep && kt >= 302 && (kt % 150) == 2);
            if (down) { fprintf(stderr, "test_key DOWN 0x%08X at tick %d\n", tk, kt); nga_send_key(ctx, tk, 1); }
            if (up)   { fprintf(stderr, "test_key UP 0x%08X at tick %d\n", tk, kt); nga_send_key(ctx, tk, 0); }
        }
        if (tgk) {
            uint32_t gsc = nga_get_game_scene_ptr();
            if (gsc) {
                static int gkt = 0; gkt++;
                uint32_t ball = guest_read32(gsc + 0xE4u);
                uint32_t form = (ball >= HEAP_BASE && ball < HEAP_BASE + HEAP_SIZE) ? guest_read32(ball + 0x1D8u) : 99u;
                if (gkt == 180 || gkt == 300 || gkt == 420 || gkt == 540) {
                    fprintf(stderr, "test_game_key DOWN 0x%08X at gtick %d (form=%u)\n", tgk, gkt, form);
                    nga_send_key(ctx, tgk, 1);
                } else if (gkt == 183 || gkt == 303 || gkt == 423 || gkt == 543) {
                    nga_send_key(ctx, tgk, 0);
                } else if (gkt == 240 || gkt == 360 || gkt == 480 || gkt == 600) {
                    fprintf(stderr, "test_game_key POST at gtick %d (form=%u)\n", gkt, form);
                }
            }
        }
    }
    if (aligned == 0x3B8A4u) { hle_load_scene = ctx->r[0]; hle_pump_total = 0; }
    if (aligned == 0x0003E168u) {
        nga_active_menu = ctx->r[0];
        nga_active_menu_frame = nga_frame_count;
        if (nga_active_menu && nga_fb_w > 0u && nga_fb_h > 0u) {
            uint32_t cur = guest_read32(nga_active_menu + 0x80u);
            if (cur >= HEAP_BASE && cur < HEAP_BASE + HEAP_SIZE - 0xA4u) {
                nga_menu_relayout_page(cur, nga_fb_w, nga_fb_h);
            }
        }
        /* Skip the offline "Submit score to N-Gage Arena?" prompt (Menu page 19)
           after completing a bonus/score level: redirect page 18's SK_OK softkey
           from cmd=40/targetPage=19 directly to cmd=3/targetPage=-1 (return to
           worldmap, matching normal level complete page 17 and page 19's SK_NO).
           Local high scores and settings.sav are already saved in GameFlowManager
           at 0x32360 before page 18 is entered, and saved again on cmd=3. */
        static uint32_t arena_skip_menu = 0;
        uint32_t menu = ctx->r[0];
        if (menu && menu != arena_skip_menu) {
            uint32_t pages = guest_read32(menu + 0x74u);
            if (pages >= HEAP_BASE && pages < HEAP_BASE + HEAP_SIZE - 23u * 4u) {
                uint32_t page18 = guest_read32(pages + 18u * 4u);
                if (page18 >= HEAP_BASE && page18 < HEAP_BASE + HEAP_SIZE - 0x90u &&
                    guest_read32(page18 + 0x88u) == 18u) {
                    uint32_t sk_arr = guest_read32(page18 + 0x50u);
                    if (sk_arr >= HEAP_BASE && sk_arr < HEAP_BASE + HEAP_SIZE - 8u) {
                        uint32_t sk0 = guest_read32(sk_arr);
                        if (sk0 >= HEAP_BASE && sk0 < HEAP_BASE + HEAP_SIZE - 0x80u &&
                            guest_read32(sk0 + 0x7Cu) == 7u &&
                            guest_read32(sk0 + 0x10u) == 40u &&
                            guest_read32(sk0 + 0x14u) == 19u) {
                            guest_write32(sk0 + 0x10u, 3u);
                            guest_write32(sk0 + 0x14u, 0xFFFFFFFFu);
                            /* Remove legacy/online items from menus:
                               - locId=15: "Rankings" (Main Menu)
                               - locId=23: "Keys" (Options; replaced by Port Settings -> CONTROLS)
                               - locId=24: "Display" (Options; legacy Symbian orientation) */
                            for (uint32_t pi = 0; pi < 23u; pi++) {
                                uint32_t pg = guest_read32(pages + pi * 4u);
                                if (pg < HEAP_BASE || pg >= HEAP_BASE + HEAP_SIZE - 0x90u) continue;
                                uint32_t arr = guest_read32(pg + 0x44u);
                                uint32_t cnt = guest_read32(pg + 0x48u);
                                if (arr >= HEAP_BASE && arr < HEAP_BASE + HEAP_SIZE && cnt <= 32u) {
                                    uint32_t orig_y[32];
                                    for (uint32_t j = 0; j < cnt; j++) {
                                        uint32_t it = guest_read32(arr + j * 4u);
                                        orig_y[j] = (it >= HEAP_BASE && it < HEAP_BASE + HEAP_SIZE - 0x80u)
                                                    ? guest_read32(it + 0x24u) : 0u;
                                    }
                                    uint32_t widx = 0;
                                    for (uint32_t j = 0; j < cnt; j++) {
                                        uint32_t it = guest_read32(arr + j * 4u);
                                        if (it >= HEAP_BASE && it < HEAP_BASE + HEAP_SIZE - 0x80u) {
                                            uint32_t lid = guest_read32(it + 0x7Cu);
                                            if (lid == 15u || lid == 18u || lid == 23u || lid == 24u) continue;
                                        }
                                        if (widx != j) {
                                            guest_write32(arr + widx * 4u, it);
                                            if (it >= HEAP_BASE && it < HEAP_BASE + HEAP_SIZE - 0x80u) {
                                                guest_write32(it + 0x24u, orig_y[widx]);
                                            }
                                        }
                                        widx++;
                                    }
                                    if (widx != cnt) guest_write32(pg + 0x48u, widx);
                                }
                            }
                            arena_skip_menu = menu;
                        }
                    }
                }
            }
        }
    }
    if (nga_any_lookup_trace()) {
    if (getenv("HLE_UNWIND_TRACE2")) {
        static uint32_t ring[32]; static unsigned ri;
        if ((aligned < 0x70000000u || aligned >= 0x72000000u) && aligned < 0x20000000u) ring[ri++ % 32] = aligned;
        if (aligned < 0x1000) {
            fprintf(stderr, "miss trail:");
            for (int i = 0; i < 32; i++) fprintf(stderr, " %08X", ring[(ri + i) % 32]);
            fprintf(stderr, "\n");
        }
    }
    if (getenv("NGA_NR_MATRIX_TRACE") && aligned == 0x0007A514u) {
        static int a3log;
        if (a3log++ < 6) {
            float fov, near_p, far_p, asp;
            uint32_t u_fov = ctx->r[1], u_near = ctx->r[2], u_far = ctx->r[3];
            uint32_t u_asp = guest_read32(ctx->r[13] + 0u);
            memcpy(&fov, &u_fov, 4); memcpy(&near_p, &u_near, 4);
            memcpy(&far_p, &u_far, 4); memcpy(&asp, &u_asp, 4);
            fprintf(stderr, "7A514 r0=0x%08X rect=(%d,%d,%d,%d) fov=%.4f near=%.4f far=%.4f asp=%.4f lr=0x%08X\n",
                ctx->r[0],
                (int)guest_read32(ctx->r[0]+0xECu), (int)guest_read32(ctx->r[0]+0xF0u),
                (int)guest_read32(ctx->r[0]+0xF4u), (int)guest_read32(ctx->r[0]+0xF8u),
                fov, near_p, far_p, asp, ctx->r[14]);
        }
    }
    if (getenv("NGA_NR_MATRIX_TRACE") && aligned == 0x0009B680u) {
        fprintf(stderr, "9b680 r0=0x%08X r1=0x%08X lr=0x%08X args=(%d,%d,%d,%d,%d,%d,0x%08X)\n",
            ctx->r[0], ctx->r[1], ctx->r[14],
            (int)guest_read32(ctx->r[1]+0), (int)guest_read32(ctx->r[1]+4),
            (int)guest_read32(ctx->r[1]+8), (int)guest_read32(ctx->r[1]+12),
            (int)guest_read32(ctx->r[1]+16), (int)guest_read32(ctx->r[1]+20),
            guest_read32(ctx->r[1]+24));
    }
    if (getenv("NGA_NR_MATRIX_TRACE") && (aligned == 0x0009B900u || aligned == 0x0009B940u || aligned == 0x0009B88Cu)) {
        static int mlog2;
        if (mlog2++ < 8) {
            fprintf(stderr, "%08X r0=0x%08X r1=0x%08X lr=0x%08X m=[%d %d %d %d] [%d %d %d %d] [%d %d %d %d]\n",
                aligned, ctx->r[0], ctx->r[1], ctx->r[14],
                (int)guest_read32(ctx->r[1]+0), (int)guest_read32(ctx->r[1]+4), (int)guest_read32(ctx->r[1]+8), (int)guest_read32(ctx->r[1]+12),
                (int)guest_read32(ctx->r[1]+16), (int)guest_read32(ctx->r[1]+20), (int)guest_read32(ctx->r[1]+24), (int)guest_read32(ctx->r[1]+28),
                (int)guest_read32(ctx->r[1]+32), (int)guest_read32(ctx->r[1]+36), (int)guest_read32(ctx->r[1]+40), (int)guest_read32(ctx->r[1]+44));
        }
    }
    if (getenv("NGA_MENU_TRACE") && aligned == 0x0003E308u) {
        fprintf(stderr, "MENU_CLOSE lr=0x%08X\n", ctx->r[14]);
    }
    if (getenv("NGA_MENU_TRACE") && aligned == 0x0003E168u) {
        static int mcnt;
        mcnt++;
        if ((mcnt >= 165 && mcnt <= 205) || (mcnt % 20) == 1) {
            uint32_t p1 = ctx->r[0], g = guest_read32(0x00400058u);
            float t, dur, dt = 0.0f, sy = 0.0f;
            uint32_t ut = guest_read32(p1 + 0x84u), ud = guest_read32(p1 + 0x88u);
            uint32_t udt = g ? guest_read32(g + 0x3C4u) : 0;
            memcpy(&t, &ut, 4); memcpy(&dur, &ud, 4); memcpy(&dt, &udt, 4);
            uint32_t m = guest_read32(p1 + 0x80u), m94 = m ? guest_read32(m + 0x94u) : 0;
            uint32_t usy = m ? guest_read32(m + 0x68u) : 0; memcpy(&sy, &usy, 4);
            fprintf(stderr, "MENU #%d state=%u t=%.3f dur=%.3f dt=%.4f m94=%u yo0=%d\n",
                mcnt, guest_read32(p1 + 0x8Cu), t, dur, dt, m94,
                (m && guest_read32(m + 0x48u)) ? (int)guest_read32(guest_read32(guest_read32(m + 0x44u)) + 0x2cu) : -1);
            if (mcnt == 201 && m) {
                uint32_t arr = guest_read32(m + 0x44u), cnt = guest_read32(m + 0x48u);
                for (uint32_t i = 0; i < cnt && i < 6; i++) {
                    uint32_t it = guest_read32(arr + i * 4u);
                    fprintf(stderr, "  item[%u]=0x%08X vt=0x%08X x=%d y=%d w=%d h=%d xo=%d yo=%d\n",
                        i, it, guest_read32(it), (int)guest_read32(it+0x10), (int)guest_read32(it+0x14),
                        (int)guest_read32(it+0x18), (int)guest_read32(it+0x1c), (int)guest_read32(it+0x28), (int)guest_read32(it+0x2c));
                }
            }
        }
    }
    if (getenv("NGA_CAM_TRACE") && aligned == 0x00083A68u) {
        static int ccnt;
        if ((ccnt++ % 100) == 0) {
            uint32_t p3 = ctx->r[2];
            float c[12], b1[12] = {0};
            for (int k = 0; k < 12; k++) { uint32_t u = guest_read32(p3 + 0x74u + (uint32_t)k * 4u); memcpy(&c[k], &u, 4); }
            uint32_t nodes = guest_read32(p3 + 0x13Cu), ncnt = guest_read32(p3 + 0x140u);
            if (ncnt > 1) {
                uint32_t nd = guest_read32(nodes + 4u);
                for (int k = 0; k < 12; k++) { uint32_t u = guest_read32(nd + 8u + (uint32_t)k * 4u); memcpy(&b1[k], &u, 4); }
            }
            fprintf(stderr, "CAM #%d pos=(%.1f, %.1f, %.1f) fwd=(%.3f, %.3f, %.3f) bird1=(%.1f, %.1f, %.1f) fwd=(%.2f, %.2f, %.2f)\n",
                ccnt, c[3], c[7], c[11], c[2], c[6], c[10], b1[3], b1[7], b1[11], b1[2], b1[6], b1[10]);
        }
    }
    if (getenv("NGA_NR_MATRIX_TRACE") && aligned == 0x00083A68u) {
        static int mlog4;
        if (mlog4++ < 2) {
            uint32_t p3 = ctx->r[2];
            float c[12], v[12];
            for (int k = 0; k < 12; k++) {
                uint32_t u1 = guest_read32(p3 + 0x74u + (uint32_t)k * 4u); memcpy(&c[k], &u1, 4);
                uint32_t u2 = guest_read32(p3 + 0xA4u + (uint32_t)k * 4u); memcpy(&v[k], &u2, 4);
            }
            fprintf(stderr, "83A68 p3=0x%08X +3a=%d cam(+74)=[%.3f %.3f %.3f %.3f] [%.3f %.3f %.3f %.3f] [%.3f %.3f %.3f %.3f]\n",
                p3, (int16_t)(guest_read32(p3 + 0x38u) >> 16),
                c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], c[9], c[10], c[11]);
            fprintf(stderr, "  view(+A4)=[%.3f %.3f %.3f %.3f] [%.3f %.3f %.3f %.3f] [%.3f %.3f %.3f %.3f]\n",
                v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11]);
            uint32_t nodes = guest_read32(p3 + 0x13Cu);
            uint32_t ncnt = guest_read32(p3 + 0x140u);
            uint32_t worlds = guest_read32(p3 + 0x130u);
            fprintf(stderr, "  nodes=0x%08X cnt=%u worlds=0x%08X\n", nodes, ncnt, worlds);
            for (uint32_t ni = 0; ni < ncnt && ni < 20; ni++) {
                uint32_t nd = guest_read32(nodes + ni * 4u);
                uint32_t par = guest_read32(nd + 0x3Cu);
                int16_t par_idx = par ? (int16_t)(guest_read32(par + 0x38u) >> 16) : -1;
                float lm[12], wm[12];
                for (int k = 0; k < 12; k++) {
                    uint32_t u1 = guest_read32(nd + 8u + (uint32_t)k * 4u); memcpy(&lm[k], &u1, 4);
                    uint32_t u2 = guest_read32(worlds + ni * 0x30u + (uint32_t)k * 4u); memcpy(&wm[k], &u2, 4);
                }
                fprintf(stderr, "    n[%2u]=0x%08X par=%2d local=[%.2f %.2f %.2f %.1f|%.2f %.2f %.2f %.1f|%.2f %.2f %.2f %.1f] world3x3=[%.2f %.2f %.2f|%.2f %.2f %.2f|%.2f %.2f %.2f]\n",
                    ni, nd, par_idx,
                    lm[0], lm[1], lm[2], lm[3], lm[4], lm[5], lm[6], lm[7], lm[8], lm[9], lm[10], lm[11],
                    wm[0], wm[1], wm[2], wm[4], wm[5], wm[6], wm[8], wm[9], wm[10]);
            }
        }
    }
    if (getenv("NGA_NR_MATRIX_TRACE") && aligned == 0x0007D9B0u) {
        static int mlog3;
        if (mlog3++ < 6) {
            float f[12] = {0};
            if (ctx->r[2] >= 0x10000000u && ctx->r[2] < 0x30000000u)
                for (int k = 0; k < 12; k++) { uint32_t u = guest_read32(ctx->r[2] + (uint32_t)k * 4u); memcpy(&f[k], &u, 4); }
            fprintf(stderr, "7D9B0 r0=0x%08X mode=%u mat=0x%08X lr=0x%08X f=[%.4f %.4f %.4f %.4f] [%.4f %.4f %.4f %.4f] [%.4f %.4f %.4f %.4f]\n",
                ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[14],
                f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11]);
        }
    }
    if (aligned == 0x0005BE7Cu && getenv("NGA_RETLOG")) {
        static unsigned n;
        if (++n <= 5) fprintf(stderr, "create-ret #%u r0=0x%08X\n", n, ctx->r[0]);
    }
    }
    if (aligned == 0x0007A514u && gles_ready) {
        float near_v = 0.0f, far_v = 0.0f;
        uint32_t u_near = ctx->r[2], u_far = ctx->r[3];
        memcpy(&near_v, &u_near, 4);
        memcpy(&far_v, &u_far, 4);
        if (near_v > 0.01f && far_v > near_v) {
            gles_near_p = near_v;
            gles_far_p = far_v;
        }
    }
    if (aligned == 0x0007A514u && gles_ready && nga_fb_w > 0u && nga_fb_h > 0u) {
        static int cam_dist_env_checked = 0;
        if (!cam_dist_env_checked) {
            cam_dist_env_checked = 1;
            const char *ce = getenv("NGA_KEEP_CAM_DIST");
            if (ce && ce[0] == '0') nga_keep_cam_dist = 0;
        }
        float asp = (float)nga_fb_w / (float)nga_fb_h;
        float orig_fov = 0.0f;
        uint32_t u_in = ctx->r[1];
        memcpy(&orig_fov, &u_in, 4);
        if (asp > 0.755f && orig_fov > 0.1f && orig_fov < 3.0f) {
            /* Equal-area / constant-diagonal FOV scaling from 3:4 portrait:
               at 4:3 landscape this is an exact 90-deg rotation of 240x320;
               at 16:9+ it gives wide Hor+ view while capping hFOV below the
               NRenderer fixed-point clipper's corner-cull threshold. Record the
               exact vertical zoom ratio (tan_h_orig / tan_h) so KEEP CAM DIST
               can pull the camera back proportionally to preserve portrait framing. */
            float tan_h_orig = tanf(orig_fov * 0.5f);
            float tan_h = tan_h_orig * sqrtf(0.75f / asp);
            if (tan_h > 1.28f) tan_h = 1.28f;
            if (tan_h < 0.1f) tan_h = 0.1f;
            float sc = tan_h_orig / tan_h;
            if (sc < 1.0f) sc = 1.0f;
            if (sc > 2.5f) sc = 2.5f;
            nga_cam_dist_scale = sc;
            float new_fov = 2.0f * atanf(tan_h);
            uint32_t u_fov, u_asp;
            memcpy(&u_fov, &new_fov, 4);
            memcpy(&u_asp, &asp, 4);
            ctx->r[1] = u_fov;
            guest_write32(ctx->r[13] + 0u, u_asp);
        } else {
            nga_cam_dist_scale = 1.0f;
        }
    }
    if ((aligned == 0x000D293Cu || aligned == 0x00019C6Cu || aligned == 0x000D2800u) &&
        nga_keep_cam_dist && nga_cam_dist_scale > 1.001f && !nga_in_cam_pos_hook) {
        return nga_cam_pos_trampoline;
    }
    if ((aligned == 0x000560C0u || aligned == 0x000555BCu || aligned == 0x00046A40u) &&
        !nga_in_all_levels_hook) {
        return nga_all_levels_trampoline;
    }
    /* Non-destructive All Forms Unlocked when ALL LEVELS/FORMS cheat is ON:
       handled directly in the normal 0x1AC98 per-frame path below (no nested
       hle_call_guest4_ret wrapper around the main tick). */
    if (aligned == 0x00024640u) {
        nga_death_scene_frame = nga_frame_count;
        if (nga_cheat_inf_health && !nga_in_death_scene_hook) {
            return nga_death_scene_trampoline;
        }
    }
    if ((aligned == 0x0004F8DCu || aligned == 0x00050D80u) && !nga_in_tut_hook) {
        return nga_tutorial_text_trampoline;
    }
    if (aligned == 0x000300FCu && nga_cheat_inf_health && ctx->r[1] == 0x16u) {
        uint32_t settings = nga_get_settings_ptr();
        if (settings) {
            int32_t lives = (int32_t)guest_read32(settings + 0x98u);
            if (lives < 99) guest_write32(settings + 0x98u, (uint32_t)(lives + 1));
        }
    }
    if (aligned == 0x000CE418u && (nga_cheat_speed_mult > 10 || nga_cheat_jump_mult > 10)) {
        uint32_t lr = ctx->r[14] & ~1u;
        if (nga_cheat_jump_mult > 10 && lr >= 0x0004B4B0u && lr < 0x0004BCD0u) {
            float mag;
            memcpy(&mag, &ctx->r[2], 4);
            mag *= (float)nga_cheat_jump_mult * 0.1f;
            memcpy(&ctx->r[2], &mag, 4);
        } else if (nga_cheat_speed_mult > 10 && lr >= 0x000286C0u && lr < 0x00029D5Cu) {
            float mag;
            memcpy(&mag, &ctx->r[2], 4);
            mag *= (float)nga_cheat_speed_mult * 0.1f;
            memcpy(&ctx->r[2], &mag, 4);
        }
    }
    if ((aligned == 0x00048E20u || aligned == 0x000286C0u) &&
        (nga_cheat_speed_mult > 10 || nga_cheat_jump_mult > 10 || nga_touch_moving) &&
        !nga_in_speed_cap_hook) {
        return nga_speed_cap_trampoline;
    }
    if (aligned == 0x0002ECE8u && gles_persp_fix) {
        static int smooth_env_checked = 0;
        if (!smooth_env_checked) {
            smooth_env_checked = 1;
            const char *se = getenv("NGA_3D_SMOOTH");
            if (se && se[0] == '0') gles_persp_fix = 0;
        }
        if (gles_persp_fix) return nga_smooth_camera_trampoline;
    }
    if (aligned == 0x0009B680u || aligned == 0x0009B900u || aligned == 0x0009B88Cu)
        bbv_sync_n3d(ctx);
    if (aligned == 0x0009B680u && gles_ready && ctx->r[1] >= 0x10000000u && ctx->r[1] < 0x30000000u) {
        uint32_t vp = ctx->r[1];
        uint32_t focal = guest_read32(vp + 24u);
        gles_active_vp_scale = 1u;
        gles_vp_cx = (float)(nga_fb_w / 2u);
        gles_vp_cy = (float)(nga_fb_h / 2u);
        gles_vp_focal = (float)focal;
        guest_write32(vp + 0u, 0u);
        guest_write32(vp + 4u, 0u);
        guest_write32(vp + 8u, nga_fb_h);
        guest_write32(vp + 12u, nga_fb_w);
        guest_write32(vp + 16u, nga_fb_w / 2u);
        guest_write32(vp + 20u, nga_fb_h / 2u);
    }
    if (aligned == 0x0007B0E8u) {
        nga_ensure_window();
        if (gles_ready && ctx->r[0] >= 0x20000000u && ctx->r[0] < 0x30000000u) {
            nga_render_ctx = ctx->r[0];
            nga_write_render_dims(nga_render_ctx);
            uint32_t clr = guest_read32(ctx->r[0] + 0x104u);
            if ((clr & 0x00FFFFFFu) == 0x00FF00FFu) {
                clr &= 0xFF000000u;
                guest_write32(ctx->r[0] + 0x104u, clr);
            }
            gles_clear_argb = clr;
            gles_clear_z = host_read8(ctx, ctx->r[0] + 0x119u) ? 1 : 0;
            gles_pending_clear = 1;
        }
    }
    if (gles_ready && gles_enabled && gles_is_nr_tri_fn(aligned)) {
        if (LIKELY(fast_ok)) nga_fast_cache_put(address, gles_nr_trampoline);
        return gles_nr_trampoline;
    }
    if (aligned == 0x000BC2F0u) {
        nga_n3d_ctx = ctx->r[0];
        nga_n3d_arg1 = ctx->r[1];
        nga_n3d_arg2 = ctx->r[2];
    }
    if (aligned == 0x1AC98u && hle_framebuffer && !nga_in_all_forms_hook) {
        nga_guard_lock_lives_event();
        nga_guard_bt_progress(ctx);
        static uint32_t last_af_game_sc = 0u;
        static int last_af_cheat = -1;
        uint32_t af_settings = nga_get_settings_ptr();
        uint32_t af_game_sc = nga_get_game_scene_ptr();
        if (nga_cheat_all_levels && af_game_sc && af_settings) {
            if (!nga_all_forms_spoofed) {
                uint32_t cur = guest_read32(af_settings + 0x90u);
                if (cur < 12u) {
                    nga_all_forms_orig_norm = cur;
                    guest_write32(af_settings + 0x90u, 12u);
                    nga_all_forms_spoofed = 1;
                }
            }
        } else if (nga_all_forms_spoofed) {
            if (af_settings && guest_read32(af_settings + 0x90u) == 12u) {
                guest_write32(af_settings + 0x90u, nga_all_forms_orig_norm);
            }
            nga_all_forms_spoofed = 0;
        }
        if (af_game_sc) {
            if (af_game_sc != last_af_game_sc || nga_cheat_all_levels != last_af_cheat) {
                uint32_t real_norm = nga_all_forms_spoofed ? nga_all_forms_orig_norm
                                     : (af_settings ? guest_read32(af_settings + 0x90u) : 0u);
                float want_forms = nga_cheat_all_levels ? 3.0f
                                   : (real_norm <= 4u ? 1.0f : (real_norm <= 8u ? 2.0f : 3.0f));
                nga_sync_openballforms(ctx, af_game_sc, want_forms);
                last_af_game_sc = af_game_sc;
                last_af_cheat = nga_cheat_all_levels;
            }
        } else {
            last_af_game_sc = 0u;
            last_af_cheat = -1;
        }
        union { float f; uint32_t u; } dtu;
        dtu.u = ctx->r[1];
        nga_last_dt = dtu.f;
        nga_frame_count++;
        if (UNLIKELY(ev_tr)) {
            uint32_t app = ctx->r[0];
            uint32_t gfm = (app >= 0x20000000u && app < 0x30000000u) ? guest_read32(app + 0x270u) : 0u;
            uint32_t settings = (app >= 0x20000000u && app < 0x30000000u) ? guest_read32(app + 0x3DCu) : 0u;
            uint32_t nsc = gfm ? guest_read32(gfm + 0x128u) : 0u;
            uint32_t sarr = gfm ? guest_read32(gfm + 0x124u) : 0u;
            uint32_t top = (nsc > 0 && sarr) ? guest_read32(sarr + (nsc - 1u) * 4u) : 0u;
            uint32_t top_vt = top ? guest_read32(top) : 0u;
            if (nga_frame_count % 15 == 0 || (top && guest_read32(top + 0x28u) != 0)) {
                fprintf(stderr, "F=%llu nsc=%u top=0x%08X(vt=0x%08X) fade=%u tris=%d spr=%d had3d=%d lvl=%u gfm10=%u\n",
                        (unsigned long long)nga_frame_count, nsc, top, top_vt,
                        top ? guest_read32(top + 0x28u) : 0u,
                        gles_frame_tris, gles_2d_sprite_count, gles_had_3d_scene,
                        settings ? guest_read32(settings + 0x90u) : 0u,
                        gfm ? guest_read32(gfm + 0x10u) : 0u);
            }
        }
        nga_ensure_window();
        nga_audio_pump(ctx);
        if (nga_window && !nga_window_failed) {
            static const uint64_t step_ns_tbl[5] = {
                33333333ull, /* 30 FPS (Orig) */
                16666667ull, /* 60 FPS */
                 8333333ull, /* 120 FPS */
                       0ull, /* VSync (swap interval = 1) */
                       0ull, /* Uncapped */
            };
            uint64_t step_ns = nga_realtime_clock() ? step_ns_tbl[nga_fps_mode] : 0ull;
#ifdef __vita__
            if (nga_fps_mode == 0) step_ns = 0;
#endif
            if (step_ns > 0ull) {
                uint64_t now = nga_monotonic_ns();
                if (nga_next_tick_ns == 0) nga_next_tick_ns = now;
                if (now < nga_next_tick_ns) {
                    SDL_DelayPrecise(nga_next_tick_ns - now);
                }
                now = nga_monotonic_ns();
                if (now > nga_next_tick_ns + 100000000ull) nga_next_tick_ns = now;
                nga_next_tick_ns += step_ns;
            }
            nga_present(ctx);
            nga_dirty = 0;
        }
    }

    if (aligned >= HLE_CALL_BASE && aligned < HLE_CALL_BASE + HLE_MAX_CALLS * HLE_CALL_STRIDE) {
        hle_current = (int)((aligned - HLE_CALL_BASE) / HLE_CALL_STRIDE);
        return hle_callback;
    }
    if (aligned >= STUB_BASE && aligned < STUB_BASE + (uint32_t)harness->import_count * STUB_STRIDE) {
        harness->current_import = (int)((aligned - STUB_BASE) / STUB_STRIDE);
        return import_stub;
    }
    if (aligned == 0x00035F74u && gles_ready && gles_enabled) {
        uint32_t sc = ctx->r[0];
        if (sc >= HEAP_BASE && sc < HEAP_BASE + HEAP_SIZE - 0x40u) {
            uint32_t tt = guest_read32(sc + 0x28u);
            if (tt >= 1u && tt <= 4u) {
                gles_trans_type = (int)tt;
                gles_trans_cx   = (float)(int32_t)guest_read32(sc + 0x2Cu);
                gles_trans_cy   = (float)(int32_t)guest_read32(sc + 0x30u);
                gles_trans_t    = nga_read_f32(sc + 0x34u);
                gles_trans_dur  = nga_read_f32(sc + 0x38u);
            }
        }
    }
    if (aligned == 0x3B8A4u) { hle_load_scene = ctx->r[0]; hle_pump_total = 0; }
    if (nga_any_lookup_trace()) {
    if (getenv("NGA_AUDIO_TRACE") && (aligned == 0x00008CB8u || aligned == 0x00008E18u || aligned == 0x00008FF4u)) {
        fprintf(stderr, "AUDIO fn=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X lr=0x%08X\n",
            aligned, ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[14]);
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
    if (getenv("HLE_THROW_TRACE")) {
        if (aligned == 0x8E538u || aligned == 0x8E48Cu) {
            fprintf(stderr, "throwseq entry=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X lr=0x%08X\n",
                    aligned, ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3], ctx->r[14]);
        }
        if (aligned == 0x000D1958u) {
            int sid = (int)guest_read32(ctx->r[1]);
            uint32_t mgr = guest_read32(0x00400234u);
            char msg[128] = {0};
            if (mgr && sid >= 0) {
                uint32_t tab = guest_read32(mgr + 0x1A4u);
                uint32_t sptr = tab ? guest_read32(tab + (uint32_t)sid * 4u) : 0;
                if (sptr) {
                    for (int i = 0; i < 127; i++) {
                        uint16_t ch = host_read16(ctx, sptr + (uint32_t)i * 2u);
                        if (!ch) break;
                        msg[i] = (ch < 128) ? (char)ch : '?';
                    }
                }
            }
            fprintf(stderr, "throw d1958 r0=0x%08X r1=0x%08X lr=0x%08X sid=%d msg=\"%s\"\n",
                    ctx->r[0], ctx->r[1], ctx->r[14], sid, msg);
        }
    }
    if (getenv("HLE_CALLER_TRACE") && (aligned == 0x9370Cu || aligned == 0x84BCCu)) {
        fprintf(stderr, "caller fn=0x%08X lr=0x%08X r0=0x%08X\n", aligned, ctx->r[14], ctx->r[0]);
    }
    if (getenv("HLE_BLIT_TRACE") && aligned == 0x3D22Cu) {
        static int n = 0;
        if (++n <= 10 || n % 100000 == 0) fprintf(stderr, "blit #%d r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X\n", n, ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[3]);
    }
    if (getenv("HLE_TICK_TRACE") && aligned == 0xCC434u) {
        static int n = 0; if (++n <= 5 || n % 100000 == 0) fprintf(stderr, "tick11 #%d\n", n);
    }
    if (getenv("HLE_LOOP_TRACE") && ctx->r[14] >= 0x2614Cu && ctx->r[14] < 0x26400u) {
        static int n = 0; if (++n <= 300) fprintf(stderr, "loopcall target=0x%08X from=0x%08X r0=0x%08X\n", aligned, ctx->r[14], ctx->r[0]);
    }
    if (getenv("HLE_VCALL_TRACE") && ctx->r[14] >= 0x8C6FCu && ctx->r[14] < 0x8F000u) {
        fprintf(stderr, "vcall target=0x%08X from=0x%08X r0=0x%08X pos=%u size=%u\n", aligned, ctx->r[14], ctx->r[0], hle_plugin_pos, hle_plugin_size);
    }
    /* TEMP diagnostic (remove before milestone stable): track the loader
       manager captured from vfunc6/load's r4 across vfunc4 ticks. */
    if (getenv("HLE_LOAD_TRACE")) {
        static uint32_t load_manager = 0;
        static int load_tick = 0;
        if (aligned == 0x3B8A4u && load_manager == 0) load_manager = ctx->r[4];
        if (aligned == 0x3B034u && load_manager >= 0x20000000u && load_manager < 0x24000000u && ++load_tick % 500 == 0) {
            fprintf(stderr, "load tick=%d mgr=0x%08X", load_tick, load_manager);
            for (int i = 0; i < 0x100; i += 4) fprintf(stderr, " +%02X=%08X", i, guest_read32(load_manager + i));
            fprintf(stderr, "\n");
        }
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
        int from = getenv("NGA_DUMP_FROM") ? atoi(getenv("NGA_DUMP_FROM")) : 0;
        if ((aligned == 0x3B034u || aligned == 0x1AC98u) && step > 0 && ++seq_tick >= from && seq_tick % step == 0 && (!from || seq_no < 10) && hle_framebuffer) {
            char path[64];
            if (!seq_made) { nga_mkdir_one("tmp/fb-seq"); seq_made = 1; }
            snprintf(path, sizeof(path), "tmp/fb-seq/fb-%05d.png", ++seq_no);
            dump_framebuffer_png_to(ctx, path);
            fprintf(stderr, "fb seq: %s (tick %d)\n", path, seq_tick);
        }
    }
    }
    if (UNLIKELY((++nga_pump_counter & 65535u) == 0u)) nga_pump(ctx);
    if (aligned == 0x000092D8u) {
        ctx->r[12] += 1u;
        ctx->r[15] = 0x000092DCu;
        aligned = 0x000092DCu;
        address = 0x000092DCu;
    }
    if (aligned == 0x000092F4u) {
        ctx->r[13] -= 16u;
        guest_write32(ctx->r[13] + 0u, ctx->r[4]);
        guest_write32(ctx->r[13] + 4u, ctx->r[5]);
        guest_write32(ctx->r[13] + 8u, ctx->r[6]);
        guest_write32(ctx->r[13] + 12u, ctx->r[14]);
        ctx->r[15] = 0x000092F8u;
        aligned = 0x000092F8u;
        address = 0x000092F8u;
    }
    static struct { uint32_t addr; Code code; } entry_ht[131072];
    static int ht_ready = 0;
    if (UNLIKELY(!ht_ready)) {
        ht_ready = 1;
        for (uint32_t i = 0; i < recomp_entry_count; i++) {
            uint32_t h = (recomp_entries[i].address * 2654435761u) >> 15;
            while (entry_ht[h & 131071u].code) h++;
            entry_ht[h & 131071u].addr = recomp_entries[i].address;
            entry_ht[h & 131071u].code = recomp_entries[i].code;
        }
        for (uint32_t i = 0; i < nr_recomp_entry_count; i++) {
            uint32_t h = (nr_recomp_entries[i].address * 2654435761u) >> 15;
            while (entry_ht[h & 131071u].code) h++;
            entry_ht[h & 131071u].addr = nr_recomp_entries[i].address;
            entry_ht[h & 131071u].code = nr_recomp_entries[i].code;
        }
    }
    if (LIKELY(!nr_tr)) {
        uint32_t h = (address * 2654435761u) >> 15;
        for (;;) {
            uint32_t idx = h & 131071u;
            uint32_t a = entry_ht[idx].addr;
            if (a == address) {
                Code c = entry_ht[idx].code;
                if (LIKELY(fast_ok) && !nga_is_hooked_addr(aligned)) {
                    nga_fast_cache_put(address, c);
                }
                return c;
            }
            if (!entry_ht[idx].code) break;
            h++;
        }
    } else {
        for (uint32_t i = 0; i < recomp_entry_count; i++) {
            if (recomp_entries[i].address == address) return recomp_entries[i].code;
        }
        for (uint32_t i = 0; i < nr_recomp_entry_count; i++) {
            if (nr_recomp_entries[i].address == address) {
                if (getenv("NGA_NR_TRACE")) {
                    static uint32_t seen[128];
                    static unsigned nseen;
                    int found = 0;
                    for (unsigned k = 0; k < nseen; k++) if (seen[k] == address) { found = 1; break; }
                    if (!found && nseen < 128) {
                        seen[nseen++] = address;
                        fprintf(stderr, "nr unique #%u addr=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X lr=0x%08X (rs=0x%08X draw=0x%08X adj=0x%08X addr=0x%08X)\n",
                            nseen, address, ctx->r[0], ctx->r[1], ctx->r[2], ctx->r[14],
                            (ctx->r[0] >= 0x20000000u && ctx->r[0] < 0x24000000u) ? guest_read32(ctx->r[0] + 0x2Cu) : 0,
                            (ctx->r[0] >= 0x20000000u && ctx->r[0] < 0x24000000u) ? guest_read32(ctx->r[0] + 0x5Cu) : 0,
                            (ctx->r[0] >= 0x20000000u && ctx->r[0] < 0x24000000u) ? guest_read32(ctx->r[0] + 0x60u) : 0,
                            (ctx->r[0] >= 0x20000000u && ctx->r[0] < 0x24000000u) ? guest_read32(ctx->r[0] + 0x10u) : 0);
                    }
                    if (address == 0x11076264u && ctx->r[14] == 0x000A71CCu && ctx->r[4] >= 0x20000000u && ctx->r[4] < 0x24000000u) {
                        static int mlog;
                        if (mlog++ < 2) {
                            fprintf(stderr, "  mesh r4=0x%08X +7c=0x%08X +80=0x%08X vp=(%d,%d,%d,%d) proj=(%d,%d,0x%08X) near=0x%08X\n",
                                ctx->r[4], guest_read32(ctx->r[4] + 0x7Cu), guest_read32(ctx->r[4] + 0x80u),
                                (int)guest_read32(ctx->r[4] + 0x28u), (int)guest_read32(ctx->r[4] + 0x2Cu),
                                (int)guest_read32(ctx->r[4] + 0x30u), (int)guest_read32(ctx->r[4] + 0x34u),
                                (int)guest_read32(ctx->r[4] + 0x34u), (int)guest_read32(ctx->r[4] + 0x38u),
                                guest_read32(ctx->r[4] + 0x3Cu), guest_read32(ctx->r[4] + 0x98u));
                            fprintf(stderr, "  mat: [%d %d %d %d] [%d %d %d %d] [%d %d %d %d] +16ac=%u\n",
                                (int)guest_read32(ctx->r[4] + 0x4Cu), (int)guest_read32(ctx->r[4] + 0x50u),
                                (int)guest_read32(ctx->r[4] + 0x54u), (int)guest_read32(ctx->r[4] + 0x58u),
                                (int)guest_read32(ctx->r[4] + 0x5Cu), (int)guest_read32(ctx->r[4] + 0x60u),
                                (int)guest_read32(ctx->r[4] + 0x64u), (int)guest_read32(ctx->r[4] + 0x68u),
                                (int)guest_read32(ctx->r[4] + 0x6Cu), (int)guest_read32(ctx->r[4] + 0x70u),
                                (int)guest_read32(ctx->r[4] + 0x74u), (int)guest_read32(ctx->r[4] + 0x78u),
                                guest_read32(ctx->r[4] + 0x16ACu));
                            fprintf(stderr, "  model(+164c): [%d %d %d %d] [%d %d %d %d] [%d %d %d %d]\n",
                                (int)guest_read32(ctx->r[4] + 0x164Cu), (int)guest_read32(ctx->r[4] + 0x1650u),
                                (int)guest_read32(ctx->r[4] + 0x1654u), (int)guest_read32(ctx->r[4] + 0x1658u),
                                (int)guest_read32(ctx->r[4] + 0x165Cu), (int)guest_read32(ctx->r[4] + 0x1660u),
                                (int)guest_read32(ctx->r[4] + 0x1664u), (int)guest_read32(ctx->r[4] + 0x1668u),
                                (int)guest_read32(ctx->r[4] + 0x166Cu), (int)guest_read32(ctx->r[4] + 0x1670u),
                                (int)guest_read32(ctx->r[4] + 0x1674u), (int)guest_read32(ctx->r[4] + 0x1678u));
                            fprintf(stderr, "  view(+167c): [%d %d %d %d] [%d %d %d %d] [%d %d %d %d]\n",
                                (int)guest_read32(ctx->r[4] + 0x167Cu), (int)guest_read32(ctx->r[4] + 0x1680u),
                                (int)guest_read32(ctx->r[4] + 0x1684u), (int)guest_read32(ctx->r[4] + 0x1688u),
                                (int)guest_read32(ctx->r[4] + 0x168Cu), (int)guest_read32(ctx->r[4] + 0x1690u),
                                (int)guest_read32(ctx->r[4] + 0x1694u), (int)guest_read32(ctx->r[4] + 0x1698u),
                                (int)guest_read32(ctx->r[4] + 0x169Cu), (int)guest_read32(ctx->r[4] + 0x16A0u),
                                (int)guest_read32(ctx->r[4] + 0x16A4u), (int)guest_read32(ctx->r[4] + 0x16A8u));
                        }
                    }
                }
                return nr_recomp_entries[i].code;
            }
        }
    }
    if (getenv("HLE_UNWIND_TRACE"))
        fprintf(stderr, "lookup miss address=0x%08X lr=0x%08X r0=0x%08X r15=0x%08X thumb=%u\n", address, ctx->r[14], ctx->r[0], ctx->r[15], ctx->thumb);
    if (getenv("HLE_UNWIND_TRACE")) {
        static unsigned nm;
        if (++nm <= 4) {
            fprintf(stderr, "miss stack:");
            for (int i = 0; i < 16; i++) fprintf(stderr, " %08X", guest_read32(ctx->r[13] + (uint32_t)i * 4u));
            fprintf(stderr, "\n");
        }
    }
    if (aligned == 0x000D2900u) return hle_vfunc_000D2900;
    if (aligned == 0x000D290Cu) return hle_vfunc_000D290C;
    if (aligned == 0x000D2914u) return hle_vfunc_000D2914;
    if (aligned == 0x000D291Cu) return hle_vfunc_000D291C;
    if (aligned == 0x00059B30u || aligned == 0x0005A370u) return hle_ret_lr;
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
#ifdef NGA_NGAGE
    const char *leaf = strrchr(path, '/');
    uint8_t *data = ng_read(leaf ? leaf + 1 : path, size);
    if (!data) fail("missing cache entry", 0);
    return data;
#else
    FILE *file = fopen(path, "rb");
    if (!file) {
        nga_logf("could not open %s: %s", path, strerror(errno));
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
#endif
}

static void load_imports(Harness *harness, const char *path) {
    FILE *file = fopen(path, "r");
    if (!file) {
        nga_logf("could not open %s: %s", path, strerror(errno));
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
            resolve_fast_import(import);
        }
    }
    fclose(file);
}

static void load_image(Harness *harness, const char *dir) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/image.txt", dir);
    FILE *meta = fopen(path, "r");
    if (!meta) {
        nga_logf("could not open %s: %s", path, strerror(errno));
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

static void load_nrenderer(Harness *harness) {
    nr_image = read_file("build/nrenderer-rebased.dll", &nr_image_size);
#ifdef __vita__
    load_imports(harness, "app0:runtime/nrenderer/imports.tsv");
#else
    load_imports(harness, "build/recomp/nrenderer/imports.tsv");
#endif
}

int main(int argc, char **argv) {
#ifdef __vita__
    /* LiveArea may supply launch arguments. They are not desktop harness flags. */
    argc = 0;
    vita_boot();
#elif defined(__ANDROID__)
    const char *int_path = SDL_GetAndroidInternalStoragePath();
    if (int_path && int_path[0]) {
        nga_chdir(int_path);
        char save_dir[1024];
        snprintf(save_dir, sizeof(save_dir), "%s/saves", int_path);
        nga_setenv_nooverwrite("NGA_SAVE_DIR", save_dir);
    }
    nga_setenv_nooverwrite("NGA_FIXED_TIME", "1");
    nga_setenv_nooverwrite("NGA_WINDOW", "1");
    nga_setenv_nooverwrite("NGA_BUDGET_ROUNDS", "6");
#else
    {
        FILE *probe = fopen("build/recomp/game/image.txt", "rb");
        if (probe) {
            fclose(probe);
        } else {
#ifdef NGA_FBDEV
            char exe_path[4096];
            ssize_t elen = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
            if (elen > 0) {
                exe_path[elen] = 0;
                char *slash = strrchr(exe_path, '/');
                if (slash) { *slash = 0; nga_chdir(exe_path); }
            }
#else
            const char *base = SDL_GetBasePath();
            if (base && base[0]) nga_chdir(base);
#endif
        }
    }
    if (argc <= 1) {
        nga_setenv_nooverwrite("NGA_WINDOW", "1");
        nga_setenv_nooverwrite("NGA_FIXED_TIME", "1");
    }
#endif
#ifndef __vita__
    nga_init_logging(argc, argv);
#endif
#ifdef __vita__

#endif
#ifdef NGA_NGAGE
#ifdef __vita__
    const char *dir = "app0:runtime/game";
    const char *error = ng_open(NGA_IMAGE, NGA_CACHE, nga_log_fp);
#else
    const char *dir = "build/recomp/game";
    const char *error = ng_open("game.n-gage", "build/vita/game.cache", nga_log_fp);
#endif
    if (error) {
        nga_logf("%s", error);
        fprintf(stderr, "%s\n", error);
#ifdef __vita__
        vita_error(error);
#endif
        nga_clean_exit = 1;
        return 1;
    }
    atexit(ng_close);
    nga_logf("N-Gage cache ready");
#else
    const char *dir = "build/recomp/game";
#endif
    uint32_t start = 0x5A240;
    uint32_t budget = 1000000;
    int thumb = 0;
    static Harness harness;
    harness.trace_imports = 1;
    harness.stop_on_import = 1;
    if (argc <= 1) {
        harness.hle = 1;
        harness.stop_on_import = 0;
        harness.trace_imports = 0;
        budget = 2147483647u;
    }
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
    load_nrenderer(&harness);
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
    /* The lifter keys code to code_base with file offset 0x9C as its base,
       so the file maps at base - 0x9C (header bytes land in an unused page
       below; code and pools land exactly where lifted code expects). */
    map_region(0x11000000u - 0x9Cu, nr_image, nr_image_size);
    free(harness.text);
    free(harness.data);
    free(nr_image);
    harness.text = harness.data = nr_image = NULL;
    nga_logf("mapped images, imports=%zu heap=%u MiB", harness.import_count, HEAP_SIZE >> 20);
    hle_init(&harness);

    for (size_t i = 0; i < harness.import_count; i++) {
        /* Slots with sentinel ordinals (524411/524415, over half the table)
           are rodata (typeinfo etc.), not imports: patching them with stub
           addresses corrupts the data (e.g. DAT_000ee7fc). Real ordinals
           in this binary top out near 2082. */
        if (harness.imports[i].ordinal > 65535u) continue;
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

    if ((start & ~1u) == 0x5A240u) {
        hle_call_guest(&ctx, 0x000080C8u, 0);
        ctx.r[13] = STACK_BASE + STACK_SIZE - 0x100;
        ctx.r[14] = RETURN_SENTINEL;
        ctx.r[15] = start & ~1u;
        ctx.thumb = thumb || (start & 1);
        ctx.budget = (int32_t)budget;
        ctx.exit = 0;
    }

    uint32_t key = (start & ~1u) | ctx.thumb;
    Code code = host_lookup(&ctx, key);
    if (!code) {
        fprintf(stderr, "no generated code at 0x%08X (thumb=%u)\n", start, ctx.thumb);
        return 1;
    }

    printf("run: 0x%08X thumb=%u budget=%u\n", start & ~1u, ctx.thumb, budget);
    long rounds = 1;
    if (getenv("NGA_BUDGET_ROUNDS")) { rounds = atol(getenv("NGA_BUDGET_ROUNDS")); if (rounds < 1) rounds = 1; }
    int unlimited_play = nga_realtime_clock() && !(getenv("NGA_BUDGET_STRICT") && atoi(getenv("NGA_BUDGET_STRICT")) != 0);
    /* The host stack (and with it the guest call chain) is gone whenever
       code() returns, but the guest stack in memory still holds every
       return address: each resumed function returns to its guest caller
       via r15, so re-dispatching from r15 reconstructs the chain. */
    long refills = 0;
    long iter = 0;
    const char *loop_stop_reason = "unknown";
    for (iter = 0; ; iter++) {
        active_context = &ctx;
        code(&ctx);
        active_context = NULL;
        if (ctx.exit == EXIT_BUDGET && (unlimited_play || refills + 1 < rounds)) {
            refills++;
            ctx.budget = (int32_t)budget;
            ctx.exit = EXIT_NONE;
            printf("resume: refill %ld pc=0x%08X\n", refills + 1, ctx.r[15] & ~1u);
            nga_logf("resume: refill %ld/%s pc=0x%08X frames=%llu",
                     refills + 1, unlimited_play ? "inf" : "cap",
                     ctx.r[15] & ~1u, (unsigned long long)nga_frame_count);
            fflush(stdout);
        } else if (ctx.exit == EXIT_BUDGET) {
            loop_stop_reason = "EXIT_BUDGET (budget rounds exhausted)";
            break;
        } else if (ctx.exit == EXIT_NONE && ctx.r[15] != RETURN_SENTINEL &&
                   (unlimited_play || iter < 1000000)) {
            /* Leaf returned to its guest caller: keep going. Anything else
               (UNWIND, sentinel) ends the run exactly as before. */
        } else {
            if (ctx.exit == EXIT_UNWIND) loop_stop_reason = "EXIT_UNWIND";
            else if (ctx.r[15] == RETURN_SENTINEL) loop_stop_reason = "RETURN_SENTINEL";
            else if (iter >= 1000000) loop_stop_reason = "iter >= 1000000";
            else loop_stop_reason = "EXIT_NONE/other";
            break;
        }
        uint32_t key2 = (ctx.r[15] & ~1u) | ctx.thumb;
        code = host_lookup(&ctx, key2);
        if (!code) {
            fprintf(stderr, "resume: no code at 0x%08X\n", ctx.r[15]);
            nga_logf("STOP: resume: no code at 0x%08X (thumb=%u)", ctx.r[15], ctx.thumb);
            loop_stop_reason = "no code at resume PC";
            break;
        }
    }
    if (getenv("NGA_DUMP_END") && hle_framebuffer) dump_framebuffer_png(&ctx, 9999);
    printf("stop: exit=%u thumb=%u budget=%d hle=%d n=%u z=%u c=%u v=%u\n",
           ctx.exit, ctx.thumb, ctx.budget, harness.hle_count, ctx.n, ctx.z, ctx.c, ctx.v);
    for (int i = 0; i < 16; i++) printf("r%-2d=0x%08X%s", i, ctx.r[i], (i % 4 == 3) ? "\n" : " ");
    nga_logf("MAIN LOOP EXIT: reason=%s exit=%u iter=%ld refills=%ld/%ld",
             loop_stop_reason, ctx.exit, iter, refills + 1, rounds);
    nga_dump_trace_state(nga_log_fp, loop_stop_reason, &ctx);
    nga_clean_exit = 1;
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
