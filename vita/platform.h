#ifndef NGA_VITA_PLATFORM_H
#define NGA_VITA_PLATFORM_H
#include <stdint.h>
int vita_replace_file(const char *src, const char *dst);
void vita_boot(void);
void vita_sample_frame(uint64_t swap_ns);
const char *vita_frame_stats(void);
void vita_error(const char *message);
#endif
