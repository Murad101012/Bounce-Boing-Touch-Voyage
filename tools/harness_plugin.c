/*
 * A harness for the port's plugin layer.
 *
 * It calls the game's own plugin bootstrap (which loads the library,
 * looks the factory up and creates the object) and then asks the file
 * system for one of the game's assets.
 */
#include <stdint.h>
#include <stdio.h>

extern int FUN_0009a958(int *out);
extern int DAT_00400140;

int main(int argc, char **argv) {
    const char *name = argc > 1 ? argv[1] : "\\private\\2000AFC0\\data\\bounce.hgr";

    const int result = FUN_0009a958(&DAT_00400140);
    printf("plugin bootstrap -> %#x, file system = %p\n", (unsigned)result,
        (void *)DAT_00400140);
    if (!DAT_00400140) {
        printf("FAIL: no file system\n");
        return 1;
    }

    /* The wrapper forwards its slots one to one; slot 8 reads a file. */
    int (*read_file)(void *, const char *, void **, int *) =
        *(int (**)(void *, const char *, void **, int *))(
            (char *)DAT_00400140 + 0x20);

    void *bytes = 0;
    int length = 0;
    const int rc = read_file(DAT_00400140, name, &bytes, &length);
    printf("read \"%s\" -> rc = %d, %d bytes", name, rc, length);
    if (rc == 0 && bytes && length > 4) {
        const unsigned char *p = (const unsigned char *)bytes;
        printf(", magic = %c%c%c%c", p[0], p[1], p[2], p[3]);
    }
    printf("\n");
    return rc == 0 ? 0 : 1;
}
