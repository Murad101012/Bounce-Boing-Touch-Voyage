#include "ngage.h"
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct {
    const char *name;
    uint32_t source, packed, size, offset;
    int compression;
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
    ok = fwrite(plain ? plain : encoded, 1, r->size, out) == r->size;
done:
    free(plain);
    free(encoded);
    return ok;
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
    if (!in) return "Copy game.n-gage to " NGA_ROOT "/ and restart.";
    if (!matches(in, IMAGE_BYTES, IMAGE_CRC)) {
        fclose(in);
        if (log) fprintf(log, "expected %u bytes, CRC32 %08lX\n", IMAGE_BYTES, (unsigned long)IMAGE_CRC);
        return "Unsupported or incomplete game.n-gage. Check the file against the build version.";
    }
    char tmp[512];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", cache) >= (int)sizeof(tmp)) {
        fclose(in);
        return "Cache path too long.";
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
        return "Extraction failed. Check free space on ux0 and the session log.";
    }
    /* Vita may refuse to rename over a file. Only an invalid cache can remain. */
    remove(cache);
    if (rename(tmp, cache)) return "Cannot install game.cache. Check ux0.";
    store = fopen(cache, "rb");
    if (!store) return "Cannot reopen game.cache.";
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
    return buf;
}
