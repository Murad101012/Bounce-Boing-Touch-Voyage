/* Vita settings rows. The input handlers and row order remain shared. */
#ifndef VITA_RU_UI_H
#define VITA_RU_UI_H
#include "ui/text.h"

static int bbv_menu_rows(char lines[10][160], int locked[10]) {
    const unsigned lang = bbv_ui_language();
#define WORD(key) bbv_labels[UI_##key][lang]
#define TOGGLE(on_) ((on_) ? WORD(on) : WORD(off))
#define PAIR(i, key, value) snprintf(lines[i], sizeof lines[i], "%s: %s", WORD(key), (value))
    int n;
    if (nga_menu_tab == 0) {
        const char *modes[] = {WORD(modern), WORD(original), WORD(custom)};
        static const char *res[] = {"424X240", "480X272", "720X408", "960X544"};
        const char *fps[] = {"30 FPS", "60 FPS", "120 FPS", WORD(vsync), WORD(unlimited)};
        PAIR(0, mode, modes[nga_gfx_mode]);
        PAIR(1, renderer, gles_enabled ? "FLUXGL" : WORD(software));
        PAIR(2, resolution, res[(unsigned)gles_res_preset <= 3 ? gles_res_preset : 3]);
        PAIR(3, perspective, TOGGLE(gles_persp_fix));
        PAIR(4, filter, gles_tex_linear ? WORD(linear) : WORD(nearest));
        PAIR(5, display, "960X544");
        PAIR(6, camera, TOGGLE(nga_keep_cam_dist));
        PAIR(7, fps, fps[nga_fps_mode]);
        PAIR(8, sound, TOGGLE(!nga_audio_muted));
        for (int i = 1; i <= 7; ++i) locked[i] = (i == 5 || nga_gfx_mode != 2);
        n = 10;
    } else if (nga_menu_tab == 1) {
        PAIR(0, all, TOGGLE(nga_cheat_all_levels));
        PAIR(1, health, TOGGLE(nga_cheat_inf_health));
        snprintf(lines[2], sizeof lines[2], "%s: %d.%dX", WORD(speed),
                 nga_cheat_speed_mult/10, nga_cheat_speed_mult%10);
        snprintf(lines[3], sizeof lines[3], "%s: %d.%dX", WORD(power),
                 nga_cheat_jump_mult/10, nga_cheat_jump_mult%10);
        n = 5;
    } else {
        const char *actions[] = {WORD(forward), WORD(back), WORD(left), WORD(right), WORD(jump), WORD(form)};
        for (int i = 0; i < 6; ++i)
            snprintf(lines[i], sizeof lines[i], "%s: %s", actions[i],
                     nga_menu_rebind_idx == i ? WORD(bind) : nga_gp_btn_name(nga_gp_bind[i]));
        snprintf(lines[6], sizeof lines[6], "%s", WORD(reset));
        n = 8;
    }
    snprintf(lines[n-1], sizeof lines[0], "%s", WORD(resume));
#undef PAIR
#undef TOGGLE
#undef WORD
    return n;
}

#ifdef NGA_PROFILE
static void bbv_profile_line(char *line, size_t size) {
    unsigned slot;
    int state = bbv_prof_status(&slot);
    static const int keys[] = {UI_profile, UI_record, UI_empty, UI_limit, UI_error, UI_saved, UI_restart};
    if (state == BBV_CAPTURE_SAVED)
        snprintf(line, size, "%s: %s %04u", bbv_ui(UI_profile), bbv_ui(UI_saved), slot);
    else if (state == BBV_CAPTURE_RESTART)
        snprintf(line, size, "%s", bbv_ui(UI_restart));
    else
        snprintf(line, size, "%s: %s", bbv_ui(UI_profile),
                 state == BBV_CAPTURE_IDLE ? "L+R+SELECT" : bbv_ui(keys[state]));
}
#endif
#endif
