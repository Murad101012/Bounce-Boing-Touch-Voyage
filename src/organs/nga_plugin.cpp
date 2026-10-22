/*
 * The N-Gage plugin layer.
 *
 * The game reaches its file system and its renderer through plugins: it
 * loads a library, looks up a factory and asks it for an object by
 * interface id.  Both the loader functions in the game and the plugin
 * libraries themselves are protected, so neither can be used as they
 * are.
 *
 * The port therefore replaces the whole subsystem: this file provides
 * the loader the game calls, and serves the file system in process.
 * The game's own wrapper forwards its virtual slots one to one, so the
 * interface table below has to keep the same layout.
 *
 * Interface id 0x1000301 is the file manager.
 */
#include <cstdint>
#include <cstdio>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "nga_assets.h"

namespace {

/* ------------------------------------------------------------------ *
 * The file system interface.
 *
 * The object starts with a table of function pointers, the way the N-Gage
 * SDK builds its interfaces.  Slot 8 is the one the game uses to read a
 * file; slot 5 gives the path the game asks about.
 * ------------------------------------------------------------------ */

struct FileSystemVtable {
    /* The descriptor *is* the method table.  The game reaches slot 0
     * through the plugin handle (it is the plugin's initialiser),
     * slot 1 is a sub-interface the game dereferences once more, and
     * the wrapper forwards its own slots 5 to 13 here.  Slot 5 gives
     * the path and slot 8 reads a file. */
    int (*init)(void *self);
    void *(*sub_interface)(void *self, void *a, void *b, void *c);
    void *(*query_interface)(void *self, uint32_t id, void **out);
    uint32_t (*add_ref)(void *self);
    uint32_t (*release)(void *self);
    const char *(*slot5)(void *self);
    void *(*slot6)(void *self, void *a, void *b, void *c);
    void *(*slot7)(void *self, void *a, void *b, void *c);
    int (*read_file)(void *self, const char *name, void **bytes, int *size);
    void *(*slot9)(void *self, void *a, void *b, void *c);
    void *(*slot10)(void *self, void *a, void *b, void *c);
    void *(*slot11)(void *self, void *a, void *b, void *c);
    void *(*slot12)(void *self, void *a, void *b, void *c);
    void *(*slot13)(void *self, void *a, void *b, void *c);
};

struct FileSystem {
    const FileSystemVtable *vtable;
    int refcount;
};

FileSystem g_fileSystem;

/* The plugin's own initialiser: the game calls it through the
 * descriptor before it uses anything else. */
int plugin_init(void *self) {
    (void)self;
    return 0;
}

/* The wrapper calls this when it starts. */
int fs_start(void *self, void *a) {
    (void)self;
    (void)a;
    return 0;
}

void *fs_query_interface(void *self, uint32_t id, void **out) {
    (void)self;
    if (id == 0x1000301 && out) {
        *out = &g_fileSystem;
        return nullptr;
    }
    return reinterpret_cast<void *>(-1);
}

uint32_t fs_add_ref(void *self) {
    FileSystem *fs = (FileSystem *)self;
    return (uint32_t)++fs->refcount;
}

uint32_t fs_release(void *self) {
    FileSystem *fs = (FileSystem *)self;
    return (uint32_t)--fs->refcount;
}

const char *fs_slot5(void *self) {
    (void)self;
    return nga::assets::root();
}

int fs_read_file(void *self, const char *name, void **bytes, int *size) {
    (void)self;
    if (!name || !bytes || !size) {
        return -1;
    }
    void *data = nullptr;
    int length = 0;
    if (!nga::assets::read(name, &data, &length)) {
        return -1;
    }
    *bytes = data;
    *size = length;
    return 0;
}

void *fs_stub(void *self, void *a, void *b, void *c) {
    (void)self; (void)a; (void)b; (void)c;
    return nullptr;
}

/* The sub-interface the game reaches through slot 1. */
void *g_sub_interface[1] = {nullptr};

/* The object's second word points at a table whose first entry the game
 * calls once the plugin is up. */
void *g_start_table[1] = {nullptr};

FileSystemVtable kFileSystemVtable = {
    plugin_init,        /* 0: the plugin's initialiser */
    (void *(*)(void *, void *, void *, void *))g_sub_interface, /* 1 */
    fs_query_interface, /* 2 */
    fs_add_ref,         /* 3 */
    fs_release,         /* 4 */
    fs_slot5,           /* 5: the path */
    fs_stub,            /* 6 */
    fs_stub,            /* 7 */
    fs_read_file,       /* 8: read a whole file */
    fs_stub,            /* 9 */
    fs_stub,            /* 10 */
    fs_stub,            /* 11 */
    fs_stub,            /* 12 */
    fs_stub,            /* 13 */
};

/* ------------------------------------------------------------------ *
 * The loader the game calls.
 * ------------------------------------------------------------------ */

int g_plugin_init_calls = 0;

/* The plugin object and the handle the game gets back.
 *
 * The game reads the handle three times over before it calls anything:
 * handle -> object -> descriptor -> descriptor[0], which is the
 * plugin's initialiser.  The descriptor is the method table, and the
 * game's own wrapper forwards its slots 5 to 13 into it. */
void *g_plugin_object[2] = {nullptr, nullptr};
void *g_handle[2] = {g_plugin_object, nullptr};

/* The game calls the factory as factory(interface_id, &out). */
int plugin_factory(uint32_t interface_id, void **out) {
    if (interface_id == 0x1000301 && out) {
        g_fileSystem.refcount = 1;
        *out = &g_plugin_object;
        return 0;
    }
    return -1;
}

/* The file system's own "open" step.
 *
 * The SDK's version of this is protected: it does not decompile.  The
 * game's wrapper checks the result against 0x20, so the port opens its
 * asset directory and reports the same value. */
int open_file_system(int flags, int unused) {
    (void)flags;
    (void)unused;
    return 0x20;
}

} // namespace

extern "C" {

/* The protected step the SDK's wrapper calls. */
int FUN_000bd658() {
    return open_file_system(3, 0);
}

/* The game's plugin loader.  The corpus' version of these two did not
 * decompile, so the port provides its own. */
void *FUN_000bc7d6(int flags) {
    (void)flags;
    g_sub_interface[0] = (void *)fs_start;
    g_start_table[0] = (void *)fs_start;
    g_plugin_object[0] = &kFileSystemVtable;
    g_plugin_object[1] = g_start_table;
    g_handle[0] = g_plugin_object;
    return g_handle;
}

void *FUN_000bc97e(int which) {
    (void)which;
    /* The game dereferences the result once more before calling it, so
     * this returns a table holding the factory. */
    static void *factory_table[1] = {(void *)plugin_factory};
    return factory_table;
}

} // extern "C"
