#include "ngage.h"
#ifdef NGA_RU
#include "ru.h"
extern int nga_lang_ru;
#endif
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct {
    const char *name;
    uint32_t source, packed, size, offset;
    int compression;
    uint32_t patch_start, patch_count;
} Record;
#include "ngage_index.h"

static FILE *store;
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int matches(FILE *fp, uint32_t bytes, uint32_t expected) {
    if (!fp || fseek(fp, 0, SEEK_END) || ftell(fp) != (long)bytes || fseek(fp, 0, SEEK_SET))
        return 0;
    unsigned char buf[32768];
    uLong crc = 0;
    while (bytes) {
        size_t n = bytes < sizeof(buf) ? bytes : sizeof(buf);
        if (fread(buf, 1, n, fp) != n) return 0;
        crc = crc32(crc, buf, n);
        bytes -= n;
    }
    return crc == expected;
}

static int unpack(FILE *src, FILE *out, const Record *r) {
    uint8_t *encoded = malloc(r->packed);
    uint8_t *plain = NULL;
    int ok = 0;
    if (!encoded || fseek(src, (long)r->source, SEEK_SET) ||
        fread(encoded, 1, r->packed, src) != r->packed) goto done;
    if (r->compression) {
        z_stream zs = {0};
        plain = malloc(r->size);
        if (!plain || inflateInit2(&zs, r->compression == 1 ? 15 : -15) != Z_OK) goto done;
        zs.next_in = encoded;
        zs.avail_in = r->packed;
        zs.next_out = plain;
        zs.avail_out = r->size;
        int status = inflate(&zs, Z_FINISH);
        inflateEnd(&zs);
        if (status != Z_STREAM_END || zs.total_out != r->size) goto done;
    } else if (r->packed != r->size) goto done;
    uint8_t *buf = plain ? plain : encoded;
    for (uint32_t k = 0; k < r->patch_count; ++k) {
        const HgrPatch *p = &hgr_patches[r->patch_start + k];
        if (p->offset >= r->size) goto done;
        buf[p->offset] ^= p->mask;
    }
    ok = fwrite(buf, 1, r->size, out) == r->size;
done:
    free(plain);
    free(encoded);
    return ok;
}

int ng_has_bad_skybean02(void) {
    return store && CACHE_CRC == 0x848e9361u && CACHE_BYTES == 13812207u;
}

void ng_close(void) {
    if (store) fclose(store);
    store = NULL;
}

const char *ng_open(const char *image, const char *cache, FILE *log) {
    ng_close();
    store = fopen(cache, "rb");
    if (matches(store, CACHE_BYTES, CACHE_CRC)) {
        if (log) fprintf(log, "cache verified (%u bytes)\n", CACHE_BYTES);
        return NULL;
    }
    ng_close();
    FILE *in = fopen(image, "rb");
    if (!in) return "Скопируйте game.n-gage в папку " NGA_ROOT "/ и перезапустите игру.";
    if (!matches(in, IMAGE_BYTES, IMAGE_CRC)) {
        fclose(in);
        if (log) fprintf(log, "expected %u bytes, CRC32 %08lX\n", IMAGE_BYTES, (unsigned long)IMAGE_CRC);
        return "Образ game.n-gage повреждён или не подходит. Нужен файл размером 5 957 727 байт с CRC32 B98458AD.";
    }
    char tmp[512];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", cache) >= (int)sizeof(tmp)) {
        fclose(in);
        return "Слишком длинный путь к кэшу.";
    }
    FILE *out = fopen(tmp, "wb");
    int ok = out != NULL;
    if (log) { fprintf(log, "extracting %u records\n", (unsigned)COUNT(index_entries)); fflush(log); }
    for (size_t i = 0; ok && i < COUNT(index_entries); ++i) {
        ok = unpack(in, out, index_entries + i);
        if (!ok && log) fprintf(log, "cannot extract %s\n", index_entries[i].name);
    }
    fclose(in);
    if (out && fclose(out)) ok = 0;
    FILE *check = ok ? fopen(tmp, "rb") : NULL;
    ok = matches(check, CACHE_BYTES, CACHE_CRC);
    if (check) fclose(check);
    if (!ok) {
        remove(tmp);
        return "Ошибка распаковки. Проверьте свободное место на ux0.";
    }
    /* Vita may refuse to rename over a file. Only an invalid cache can remain. */
    remove(cache);
    if (rename(tmp, cache)) return "Не удалось записать game.cache. Проверьте ux0.";
    store = fopen(cache, "rb");
    if (!store) return "Не удалось открыть game.cache.";
    if (log) fprintf(log, "installed cache (%u bytes)\n", CACHE_BYTES);
    return NULL;
}

static const Record *lookup(const char *name) {
    size_t lo = 0, hi = COUNT(index_entries);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const Record *r = &index_entries[mid];
        int cmp = strcmp(name, r->name);
        if (!cmp) return r;
        if (cmp < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

int ng_raw_size(const char *leaf, uint32_t *size) {
#ifdef NGA_RU
    if (nga_lang_ru && (!strcmp(leaf, "localization.bin") || !strncmp(leaf, "FONT_MENU_", 10))) return 0;
#endif
    const Record *r = lookup(leaf);
    if (!store || !r) return 0;
    *size = r->size;
    return 1;
}

uint8_t *ng_read(const char *leaf, size_t *size) {
    const Record *r = NULL;
    uint32_t start = 0, len = 0;
    int renderer = !strcmp(leaf, "nrenderer-rebased.dll");
    if (!strcmp(leaf, "text.bin") || !strcmp(leaf, "data.bin")) {
        r = lookup("Bounce3D.exe");
        start = leaf[0] == 't' ? TEXT_OFFSET : DATA_OFFSET;
        len = leaf[0] == 't' ? TEXT_SIZE : DATA_SIZE;
    } else {
        r = lookup(renderer ? "NRenderer16_2000afc0.dll" : leaf);
        if (r) len = r->size;
    }
    if (!store || !r || start > r->size || len > r->size - start ||
        fseek(store, (long)(r->offset + start), SEEK_SET)) return NULL;
    uint8_t *buf = malloc(len);
    if (!buf || fread(buf, 1, len, store) != len) {
        free(buf);
        return NULL;
    }
    if (renderer) {
        for (size_t j = 0; j < COUNT(nr_relocs); j++) {
            uint32_t word;
            memcpy(&word, buf + nr_relocs[j], sizeof(word));
            word += NR_DELTA;
            memcpy(buf + nr_relocs[j], &word, sizeof(word));
        }
    }
    *size = len;
#ifdef NGA_RU
    return nga_lang_ru ? ru_localize(leaf, buf, size) : buf;
#else
    return buf;
#endif
}
