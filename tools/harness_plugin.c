/*
 * A harness for the port's plugin layer.
 *
 * It calls the game's own plugin bootstrap (which loads the library,
 * looks the factory up and creates the object) and then asks the file
 * system for one of the game's assets.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define setbuf(v) setvbuf((v), 0, _IONBF, 0)

extern int FUN_0009a958(int *out);
extern int DAT_00400140;

extern void port_patch_text_data(void);

int main(int argc, char **argv) {
    setbuf(stdout);
    setbuf(stderr);
    /* The code section's tables of function pointers are the port's
     * own; patch them before the game uses them. */
    port_patch_text_data();
    const char *name = argc > 1 ? argv[1] : "\\private\\2000AFC0\\data\\bounce.hgr";

    const int result = FUN_0009a958(&DAT_00400140);
    printf("plugin bootstrap -> %#x, file system = %p\n", (unsigned)result,
        (void *)DAT_00400140);
    if (!DAT_00400140) {
        printf("FAIL: no file system\n");
        return 1;
    }

    /* The wrapper's slots 17 and 20 are the ones the game uses to
     * reach a file. */
    void **vtable = *(void ***)DAT_00400140;
    int (*slot17)(void *, const char *, void **) = (int (*)(void *, const char *, void **))vtable[17];
    int (*slot20)(void *, const char *, void **) = (int (*)(void *, const char *, void **))vtable[20];
    printf("vtable = %p, slot17 = %p, slot20 = %p\n", (void *)vtable,
        (void *)slot17, (void *)slot20);
    for (int i = 0; i < 6; i++) {
        printf("  vtable[%d] = %p\n", i, vtable[i]);
    }

    /* Slot 17 is the file's size, slot 20 opens the file. */
    int size = 0;
    const int rc = slot17(DAT_00400140, name, &size);
    printf("size of \"%s\" -> rc = %d, %d bytes\n", name, rc, size);

    void *file = 0;
    const int rc20 = slot20(DAT_00400140, name, &file);
    printf("open -> rc = %d, file = %p\n", rc20, file);
    /* The game's own file opener: it builds the path, asks the file
     * system for the size and the file, and reads the bytes.
     *
     * Its second argument is not a C string.  The game passes a string
     * object, i.e. a pointer to the pool's integer id, so intern the
     * leaf name first.  FUN_00064dd0 initialises the pool if needed. */
    extern int *FUN_00064dd0(int *out, const char *text);
    extern int FUN_00069cc8(void *stream, int *name_id);
    printf("--- the game's own file opener ---\n");
    int name_id = -1;
    FUN_00064dd0(&name_id, "bounce.hgr");
    printf("interned id = %d\n", name_id);
    /* The game's callers hand the opener a stream object they have
     * already allocated; it is 0x8c bytes of their own stack. */
    unsigned char stream[0x100];
    memset(stream, 0, sizeof(stream));
    const int rc_game = FUN_00069cc8(stream, &name_id);
    printf("the game's file opener -> %p\n", (void *)(intptr_t)rc_game);

    if (rc20 == 0 && file) {
        /* The file object holds the bytes: read them through it. */
        void **vtable = *(void ***)file;
        int (*read)(void *, void *, int, void *) =
            (int (*)(void *, void *, int, void *))vtable[14];
        int (*get_size)(void *, void *, void *, void *) =
            (int (*)(void *, void *, void *, void *))vtable[19];
        printf("  the file's size = %d\n", get_size(file, 0, 0, 0));
        unsigned char *buf = malloc((size_t)size ? (size_t)size : 1);
        const int got = read(file, buf, size, 0);
        printf("  read %d bytes, magic = %c%c%c%c\n", got,
            buf[0], buf[1], buf[2], buf[3]);
        free(buf);
    }
    return rc == 0 ? 0 : 1;
}
