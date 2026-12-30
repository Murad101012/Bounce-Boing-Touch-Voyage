/* Optional read-only campaign overlay. The original loader owns the base
 * cache, renderer and save paths. Reject the entire overlay on mismatch. */
#include "ngage.h"
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
typedef struct {const char *name; uint32_t offset, size;} TouchItem;
#include "touch_index.h"
#ifndef TOUCH_PATH
#define TOUCH_PATH "app0:runtime/touch.bin"
#endif
static unsigned char *touch_data;
static int attempted;
static const TouchItem *find_touch(const char *name) {
    if (!attempted) {
        attempted=1;
        FILE *f=fopen(TOUCH_PATH,"rb");
        if (!f) f=fopen(NGA_ROOT "/touch.bin","rb");
        if (f) {
            unsigned char *data=malloc(TOUCH_SIZE);
            if (data && fread(data,1,TOUCH_SIZE,f)==TOUCH_SIZE && fgetc(f)==EOF &&
                !ferror(f) && crc32(0,data,TOUCH_SIZE)==TOUCH_CRC) touch_data=data;
            else free(data);
            fclose(f);
        }
    }
    if (!touch_data || !name) return NULL;
    size_t lo=0,hi=sizeof touch_index / sizeof *touch_index;
    while (lo<hi) {
        size_t mid=lo+(hi-lo)/2;
        int cmp=strcmp(name,touch_index[mid].name);
        if (!cmp) return &touch_index[mid];
        if (cmp<0) hi=mid; else lo=mid+1;
    }
    return NULL;
}
extern int __real_ng_raw_size(const char *,uint32_t *);
extern uint8_t *__real_ng_read(const char *,size_t *);
int __wrap_ng_raw_size(const char *name,uint32_t *size) {
    const TouchItem *t=find_touch(name);
    if (!t) return __real_ng_raw_size(name,size);
    *size=t->size;
    return 1;
}
uint8_t *__wrap_ng_read(const char *name,size_t *size) {
    const TouchItem *t=find_touch(name);
    if (!t) return __real_ng_read(name,size);
    uint8_t *buf=malloc(t->size);
    if (!buf) return NULL;
    memcpy(buf,touch_data+t->offset,t->size);
    *size=t->size;
    return buf;
}
