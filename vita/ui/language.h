#ifndef BBV_UI_LANGUAGE_H
#define BBV_UI_LANGUAGE_H
#include "ru.h"
#include "port_strings.h"

/* Guest getter D272C reads this field. settings+70 can still contain a
 * rejected system locale even after the manager selected a valid default. */
static unsigned bbv_ui_language(void) {
    uint32_t manager = guest_read32(0x00400088u);
    uint32_t id = 0;
    if (manager >= HEAP_BASE && manager <= HEAP_BASE + HEAP_SIZE - 0xa0u
            && !(manager & 3u) && guest_read32(manager) == 0x000f0988u)
        id = guest_read32(manager + 0x9cu);
    switch (id) {
    case 1: return 2;    /* French */
    case 3: return 3;    /* Italian */
    case 2: return 4;    /* German */
    case 4: return 5;    /* Spanish */
    case 20: return 6;   /* Simplified Chinese */
    case 73: return 7;   /* Traditional Chinese */
    case 101: return 0;  /* English in the extended layout */
    default: return nga_lang_ru ? 1 : 0;
    }
}

static const char *bbv_ui(int key) {
    return bbv_labels[key][bbv_ui_language()];
}

/* The guest's smaller font predates the overlay. Its 525 base glyphs
 * cover ASCII, but lack some Chinese characters and accented capitals. */
static const char *bbv_guest_control(int key) {
    const unsigned lang = bbv_ui_language();
    return bbv_labels[key][lang >= 6 ? 0 : lang];
}
#endif
