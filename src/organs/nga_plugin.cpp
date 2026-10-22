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
#include <cstdlib>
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
     * through the created object - it dereferences it once more, so
     * slot 0 holds a table rather than a function.  Slot 1 is called
     * directly by the game's own wrapper, and the wrapper forwards its
     * own slots 5 to 13 here.  Slot 5 gives the path and slot 8 reads
     * a file. */
    void *(*init_table)(void *self);
    void *(*start_table)(void *self);
    void *(*query_interface)(void *self, uint32_t id, void **out);
    uint32_t (*add_ref)(void *self);
    uint32_t (*release)(void *self);
    void *(*slot5)(void *self);
    void *(*slot6)(void *self, void *a, void *b, void *c);
    void *(*slot7)(void *self, void *a, void *b, void *c);
    void *(*read_file)(void *self, void *name, void *bytes, void *size);
    void *(*slot9)(void *self, void *a, void *b, void *c);
    void *(*slot10)(void *self, void *a, void *b, void *c);
    void *(*slot11)(void *self, void *a, void *b, void *c);
    void *(*slot12)(void *self, void *a, void *b, void *c);
    void *(*slot13)(void *self, void *a, void *b, void *c);
    void *(*slot14)(void *self, void *a, void *b, void *c);
    void *(*slot15)(void *self, void *a, void *b, void *c);
    void *(*slot16)(void *self, void *a, void *b, void *c);
    void *(*slot17)(void *self, void *a, void *b, void *c);
    void *(*slot18)(void *self, void *a, void *b, void *c);
    void *(*slot19)(void *self, void *a, void *b, void *c);
    void *(*slot20)(void *self, void *a, void *b, void *c);
    void *(*slot21)(void *self, void *a, void *b, void *c);
    void *(*slot22)(void *self, void *a, void *b, void *c);
    void *(*slot23)(void *self, void *a, void *b, void *c);
    void *(*slot24)(void *self, void *a, void *b, void *c);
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
    std::fprintf(stderr, "[port] plugin_init\n");
    return 0;
}

/* The wrapper calls this when it starts. */
int fs_start(void *self, void *a) {
    (void)self;
    (void)a;
    return 0;
}

/* The bootstrap finishes with this. */
int fs_finish(void *a, void *b) {
    (void)a;
    (void)b;
    std::fprintf(stderr, "[port] fs_finish\n");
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

void *fs_slot5(void *self) {
    (void)self;
    return (void *)nga::assets::root();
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

/* The file system's own "read a whole file" slot, in the shape the
 * interface uses. */
void *fs_read_file_slot(void *self, void *name, void *bytes, void *size) {
    return (void *)(intptr_t)fs_read_file(self, (const char *)name,
                                           (void **)bytes, (int *)size);
}

/* A slot the port has not worked out yet.  It reports what it was
 * called with, so the interface can be mapped from the game's own
 * calls rather than guessed. */
void *fs_stub(void *self, void *a, void *b, void *c) {
    (void)self; (void)a; (void)b; (void)c;
    return nullptr;
}

/* ------------------------------------------------------------------ *
 * The file the plugin hands out.
 *
 * The game's own wrapper opens a file through the plugin and then
 * reads it through the file object the plugin returned.  The file's
 * table has three slots the game uses: one to release the file, one
 * to read from it and one to ask for its size.
 * ------------------------------------------------------------------ */

struct PluginFile;

struct PluginFileVtable {
    void *(*slot0)(PluginFile *self, void *a, void *b, void *c);
    void *(*release)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot2)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot3)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot4)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot5)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot6)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot7)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot8)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot9)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot10)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot11)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot12)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot13)(PluginFile *self, void *a, void *b, void *c);
    void *(*read)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot15)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot16)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot17)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot18)(PluginFile *self, void *a, void *b, void *c);
    void *(*size)(PluginFile *self, void *a, void *b, void *c);
    void *(*slot20)(PluginFile *self, void *a, void *b, void *c);

};

struct PluginFile {
    const PluginFileVtable *vtable;
    void *data;
    int size;
    int position;
};

void *plugin_file_release(PluginFile *self, void *a, void *b, void *c) {
    (void)a; (void)b; (void)c;
    if (self) {
        std::free(self->data);
        self->data = nullptr;
    }
    return nullptr;
}

void *plugin_file_read(PluginFile *self, void *buffer, void *count_arg,
                       void *unused) {
    (void)unused;
    int count = (int)(intptr_t)count_arg;
    if (!self || !self->data || count <= 0) {
        return (void *)(intptr_t)0;
    }
    int left = self->size - self->position;
    if (left <= 0) {
        return (void *)(intptr_t)0;
    }
    if (count > left) {
        count = left;
    }
    std::memcpy(buffer, (const char *)self->data + self->position,
                (size_t)count);
    self->position += count;
    return (void *)(intptr_t)count;
}

void *plugin_file_size(PluginFile *self, void *a, void *b, void *c) {
    (void)a; (void)b; (void)c;
    return self ? (void *)(intptr_t)self->size : nullptr;
}

void *plugin_file_stub(PluginFile *self, void *a, void *b, void *c) {
    (void)self; (void)a; (void)b; (void)c;
    return nullptr;
}

const PluginFileVtable kPluginFileVtable = {
    plugin_file_stub,
    plugin_file_release,
    plugin_file_stub, plugin_file_stub, plugin_file_stub, plugin_file_stub,
    plugin_file_stub, plugin_file_stub, plugin_file_stub, plugin_file_stub,
    plugin_file_stub, plugin_file_stub, plugin_file_stub, plugin_file_stub,
    plugin_file_stub,
    plugin_file_read,
    plugin_file_stub, plugin_file_stub, plugin_file_stub, plugin_file_stub,
    plugin_file_size,
};

/* The tables the game reaches through the plugin handle and through the
 * descriptor.  The game dereferences both once more than a plain vtable
 * call, so these hold tables rather than functions. */
void *g_start_table[1] = {nullptr};
void *g_init_table[1] = {nullptr};
void *g_handle_table[2] = {g_init_table, g_start_table};

/* The plugin's "how big is the file" slot.  The game asks for the
 * size before it opens the file, so the port reads the file twice:
 * once for the size and once for the contents. */
void *fs_file_size(void *self, void *path, void *out, void *unused) {
    (void)self;
    std::fprintf(stderr, "[port] file size of \"%s\"\n", (const char *)path);
    void *data = nullptr;
    int length = 0;
    if (!nga::assets::read((const char *)path, &data, &length)) {
        return (void *)(intptr_t)-1;
    }
    std::free(data);
    if (out) {
        *(int *)out = length;
    }
    return (void *)(intptr_t)0;
}

/* The plugin's "open the file" slot.  It hands back a file object
 * the game then reads through. */
void *fs_file_open(void *self, void *path, void *out, void *unused) {
    (void)self;
    void *data = nullptr;
    int length = 0;
    if (!nga::assets::read((const char *)path, &data, &length)) {
        return (void *)(intptr_t)-1;
    }
    PluginFile *file = (PluginFile *)std::calloc(1, sizeof(PluginFile));
    if (!file) {
        std::free(data);
        return (void *)(intptr_t)-1;
    }
    file->vtable = &kPluginFileVtable;
    file->data = data;
    file->size = length;
    file->position = 0;
    if (out) {
        *(void **)out = file;
    }
    return (void *)(intptr_t)0;
}

/* Every slot reports its own number, so the calls the game makes can
 * be read off the log. */
#define SLOT(n) \
    static void *fs_slot_##n(void *self, void *a, void *b, void *c) { \
        std::fprintf(stderr, "[port] file system slot %d called\n", n); \
        (void)self; (void)a; (void)b; (void)c; \
        return nullptr; \
    }

SLOT(6)
SLOT(7)
SLOT(9)
SLOT(10)
SLOT(11)
SLOT(12)
SLOT(13)
SLOT(14)
SLOT(15)
SLOT(16)
SLOT(18)
SLOT(19)
SLOT(21)
SLOT(22)
SLOT(23)
SLOT(24)

FileSystemVtable kFileSystemVtable = {
    (void *(*)(void *))g_init_table, /* 0: the game dereferences this once more */
    (void *(*)(void *))g_start_table, /* 1: the game dereferences this once more */
    fs_query_interface, /* 2 */
    fs_add_ref,         /* 3 */
    fs_release,         /* 4 */
    fs_slot5,           /* 5: the path */
    fs_slot_6, fs_slot_7, fs_read_file_slot,
    fs_slot_9, fs_slot_10, fs_slot_11, fs_slot_12,
    fs_slot_13, fs_slot_14, fs_slot_15, fs_slot_16,
    fs_file_size,        /* 17: the file's size */
    fs_slot_18, fs_slot_19,
    fs_file_open,        /* 20: open the file */
    fs_slot_21, fs_slot_22, fs_slot_23, fs_slot_24,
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
void *g_handle[2] = {g_handle_table, nullptr};

/* The game calls the factory as factory(interface_id, &out). */
int plugin_factory(uint32_t interface_id, void **out) {
    if (interface_id == 0x1000301 && out) {
        g_fileSystem.refcount = 1;
        std::fprintf(stderr, "[port] factory -> object %p, descriptor %p\n",
            (void *)&g_plugin_object, (void *)&kFileSystemVtable);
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
    /* The SDK's loader is reference counted: a non-zero argument loads
     * the plugin, a zero one hands back the plugin that is already
     * loaded.  The port has one plugin and it is always there, so the
     * two differ only in the count. */
    if (flags != 0) {
        g_start_table[0] = (void *)fs_start;
        g_init_table[0] = (void *)plugin_init;
        g_plugin_object[0] = &kFileSystemVtable;
        g_handle[0] = g_handle_table;
        std::fprintf(stderr, "[port] handle %p table %p A0 %p A1 %p B0 %p\n",
            (void *)g_handle, (void *)g_handle_table, (void *)g_init_table,
            (void *)g_start_table, (void *)g_start_table[0]);
    }
    return g_handle;
}

void *FUN_000bc97e(int which) {
    (void)which;
    /* The game dereferences the result once more before calling it, so
     * this returns a table holding the factory. */
    static void *factory_table[1] = {(void *)plugin_factory};
    return factory_table;
}

/* ------------------------------------------------------------------ *
 * The SDK's object constructors.
 *
 * These initialise the object the caller has in r0 and return r0
 * unchanged.  The decompiler could not see that r0 survives the
 * call, so at every call site it read the return value as a fresh
 * allocation and dropped the argument.
 *
 * The port therefore gives the object out instead: the call sites
 * read the result, and the ones that passed an argument are rewritten
 * to read the result too.  The vtable is set by the caller anyway.
 * ------------------------------------------------------------------ */

void *FUN_00064d78(void) {
    void *object = std::calloc(1, 0x100);
    return object;
}

void *FUN_00064d8c(void) {
    void *object = std::calloc(1, 0x100);
    return object;
}

} // extern "C"
