#ifndef NGA_VITA_RU_H
#define NGA_VITA_RU_H
#include <stddef.h>
#include <stdint.h>
extern int nga_lang_ru; /* Boot layout only. The active language belongs to the guest. */
/* Takes ownership of a freshly read cache record. */
uint8_t *ru_localize(const char *leaf, uint8_t *data, size_t *size);
#endif
