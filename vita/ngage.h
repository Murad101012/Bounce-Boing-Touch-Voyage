#ifndef NGA_VITA_NGAGE_H
#define NGA_VITA_NGAGE_H
#include <stdint.h>
#include <stdio.h>

#define NGA_ROOT "ux0:data/bounce"
#define NGA_IMAGE NGA_ROOT "/game.n-gage"
#define NGA_CACHE NGA_ROOT "/game.cache"

/* One read-only cache shared by the synchronous guest loader and the HLE. */
const char *ng_open(const char *image, const char *cache, FILE *log);
void ng_close(void);
int ng_has_bad_skybean02(void);
int ng_raw_size(const char *leaf, uint32_t *size);
uint8_t *ng_read(const char *leaf, size_t *size);
#endif
