#include "platform.h"
#include "ngage.h"
#include <SDL3/SDL.h>
#include <psp2/message_dialog.h>
#include <psp2/io/stat.h>

unsigned int _newlib_heap_size_user = 128u << 20;
const SceSize sceUserMainThreadStackSize = 2u << 20;

void vita_boot(void) {
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(NGA_ROOT, 0777);
    sceIoMkdir(NGA_ROOT "/saves", 0777);
    setenv("NGA_SAVE_DIR", NGA_ROOT "/saves", 1);
    setenv("NGA_LOG_FILE", NGA_ROOT "/session.log", 1);
    setenv("NGA_WINDOW", "1", 1);
    setenv("NGA_FIXED_TIME", "1", 1);
    setenv("NGA_WIN_W", "960", 1);
    setenv("NGA_WIN_H", "544", 1);
}

/* Some ux0 filesystems refuse a rename when the destination exists.
 * Keep the previous save until the new one has been installed. */
int vita_replace_file(const char *src, const char *dst) {
    if (rename(src, dst) == 0) return 0;
    char previous[4112];
    if (snprintf(previous, sizeof(previous), "%s.bak", dst) >= (int)sizeof(previous)) return -1;
    SceIoStat info;
    if (sceIoGetstat(dst, &info) < 0 || sceIoGetstat(src, &info) < 0) return -1;
    remove(previous);
    if (rename(dst, previous)) return -1;
    if (rename(src, dst)) {
        rename(previous, dst);
        return -1;
    }
    remove(previous);
    return 0;
}

/* Native dialog also works when the custom shaders failed to compile. */
void vita_error(const char *message) {
    SDL_GL_CreateContext(NULL);
    SceMsgDialogUserMessageParam user = {0};
    user.buttonType = SCE_MSG_DIALOG_BUTTON_TYPE_OK;
    user.msg = message;
    SceMsgDialogParam param;
    sceMsgDialogParamInit(&param);
    param.mode = SCE_MSG_DIALOG_MODE_USER_MSG;
    param.userMsgParam = &user;
    if (sceMsgDialogInit(&param) < 0) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    while (sceMsgDialogGetStatus() == SCE_COMMON_DIALOG_STATUS_RUNNING) {
        glClearColor(0.03f, 0.04f, 0.08f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        vglSwapBuffers(GL_TRUE);
    }
    sceMsgDialogTerm();
}

SDL_GLContext SDL_GL_CreateContext(SDL_Window *w) {
    (void)w;
    static bool ready;
    if (!ready) {
        vglInitExtended(0, 960, 544, 24 << 20, SCE_GXM_MULTISAMPLE_NONE);
        vglApplyProfile(VGL_PROFILE_CACHED);
        ready = true;
    }
    return &ready;
}

/* Collect counters after game swaps only. Ignore the wall interval reported
   by FluxGL since it can include the entire Select pause. */
static uint64_t swap_total_ns;
static unsigned swaps, draws, compiles, samples;

void vita_sample_frame(uint64_t swap_ns) {
    VglFrameProfile p;
    swap_total_ns += swap_ns;
    ++swaps;
    if (vglGetFrameProfile(&p)) {
        draws += p.draw_calls;
        compiles += p.shader_compiles;
        ++samples;
    }
}

const char *vita_frame_stats(void) {
    static char stats[128];
    int n = snprintf(stats, sizeof(stats), "avg_swap_ms=%.2f frames=%u",
                     swaps ? (double)swap_total_ns / (swaps * 1e6) : 0.0, swaps);
    if (samples && n > 0 && n < (int)sizeof(stats))
        snprintf(stats+n, sizeof(stats)-n, " avg_draws=%.1f shaders=%u",
                 (double)draws / samples, compiles);
    swap_total_ns = swaps = draws = compiles = samples = 0;
    return stats;
}
