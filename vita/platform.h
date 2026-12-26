#ifndef NGA_VITA_PLATFORM_H
#define NGA_VITA_PLATFORM_H
int vita_replace_file(const char *src, const char *dst);
void vita_boot(void);
void vita_error(const char *message);
#endif
