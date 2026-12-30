#include "ru.h"
typedef struct {
    size_t offset, length;
    const uint8_t *insert;
} LocalePart;
#include "ru_strings.h"
#include <stdlib.h>
#include <string.h>

uint8_t *ru_localize(const char *leaf, uint8_t *data, size_t *size) {
    if (!data) return NULL;
    if (!strcmp(leaf, "localization.bin")) {
        if (*size != RU_SOURCE_LEN) goto fail;
        const LocalePart *parts = nga_lang_ru ? ru_parts : stock_parts;
        size_t count = (nga_lang_ru ? sizeof ru_parts : sizeof stock_parts) / sizeof *parts;
        size_t length = 0;
        for (size_t i = 0; i < count; i++) length += parts[i].length;
        uint8_t *out = malloc(length);
        if (!out) goto fail;
        size_t pos = 0;
        for (size_t i = 0; i < count; i++) {
            const LocalePart *p = parts+i;
            memcpy(out+pos, p->insert ? p->insert : data+p->offset, p->length);
            pos += p->length;
        }
        free(data);
        *size = length;
        return out;
    }
    if (!nga_lang_ru) return data;
    int small = !strcmp(leaf, "FONT_MENU_SMALL.bin") || !strcmp(leaf, "FONT_MENU_SMALL.ntx");
    if (!small && strcmp(leaf, "FONT_MENU_MEDIUM.bin") && strcmp(leaf, "FONT_MENU_MEDIUM.ntx"))
        return data;
    const uint8_t *extension = small ? ru_small : ru_medium;
    const int metrics = !strcmp(strrchr(leaf, '.'), ".bin");
    const size_t extra = metrics ? 66*12 : (small ? sizeof(ru_small) : sizeof(ru_medium))-794;
    if (metrics) {
        if (*size != 8 + 525*12 || data[0]!=2 || data[1]!=13) goto fail;
    } else {
        if (*size < 14 || (data[4] | (data[5]<<8)) != (small ? 346 : 537)) goto fail;
    }
    uint8_t *out = realloc(data, *size+extra);
    if (!out) goto fail;
    memcpy(out+*size, extension+(metrics ? 2 : 794), extra);
    if (metrics) {
        out[0] = (525+66)>>8;
        out[1] = (525+66)&255;
    } else {
        size_t h = (small ? 346 : 537) + extra/256;
        out[4] = h&255;
        out[5] = h>>8;
    }
    *size += extra;
    return out;
fail:
    free(data);
    *size=0;
    return NULL;
}
