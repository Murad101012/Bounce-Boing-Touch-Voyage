#!/usr/bin/env python3
"""
Generate the ARM C++ ABI glue for the port.

The game reaches the ARM EABI through the `dfpaeabi` and `drtaeabi`
imports of its E32 image.  Those are the standard ARM EABI helpers
(`__aeabi_memcpy`, `__cxa_throw`, ...), and a modern toolchain already
provides all of them in libgcc and libstdc++.

The ordinal to name mapping comes from the S60v3 export list
(build/reference/epoc9.def), whose per library blocks are in ordinal
order.  For every function the game actually imports this script writes
a small wrapper with the right signature that calls the real helper.

Usage:
    tools/mkabi.py <epoc9.def> <out.c>
"""
import collections
import re
import sys

# name -> (return type, parameter list, call arguments)
# The helpers that have a real implementation in the port.  The ARM
# runtime's own versions are not available on a modern toolchain, so
# the ones the game needs are written out here.
IMPLEMENT = {
    "__ngage_vec_ctor": """    int i;
    for (i = 0; i < n; i++) {
        ctor((char *)obj + i * sz, (char *)obj + i * sz);
    }
    return obj;
""",
    "__aeabi_memcpy": "    return memcpy(dst, src, n);\n",
    "__aeabi_memcpy2": "    return memcpy(dst, src, 2);\n",
    "__aeabi_memcpy4": "    return memcpy(dst, src, 4);\n",
    "__aeabi_memcpy8": "    return memcpy(dst, src, 8);\n",
    "__aeabi_memmove": "    return memmove(dst, src, n);\n",
    "__aeabi_memset": "    return memset(dst, c, n);\n",
    "__aeabi_memclr": "    return memset(dst, 0, n);\n",
    "__aeabi_memclr4": "    return memset(dst, 0, 4);\n",
    "__aeabi_memclr8": "    return memset(dst, 0, 8);\n",
    "__aeabi_idivmod": "    return (void *)(n / d);\n",
    "__aeabi_uidivmod": """    unsigned int q = n / d;
    if (rem) {
        *rem = n % d;
    }
    if (quo) {
        *quo = q;
    }
    return 0;
""",
    "__aeabi_ldivmod": """    long long q = n / d;
    if (rem) {
        *rem = n % d;
    }
    if (quo) {
        *quo = q;
    }
    return 0;
""",
    "__aeabi_uldivmod": """    unsigned long long q = n / d;
    if (rem) {
        *rem = n % d;
    }
    if (quo) {
        *quo = q;
    }
    return 0;
""",
    "__cxa_throw": """    /* The port does not run the game's C++ exceptions: the game
       never throws.  Report it and stop rather than carry on with a
       half-built object. */
    fprintf(stderr, "[port] the game threw an exception\\n");
    abort();
""",
    "__cxa_allocate_exception": "    return calloc(1, size);\n",
    "__cxa_free_exception": "    free(exc);\n",
    "__cxa_begin_catch": "    return exc;\n",
    "__cxa_end_catch": "",
    "__cxa_end_cleanup": "",
    "__cxa_call_unexpected": """    fprintf(stderr, "[port] an unexpected exception reached the top\\n");
    abort();
""",
    "__cxa_rethrow": """    fprintf(stderr, "[port] the game rethrew an exception\\n");
    abort();
""",
    "__cxa_guard_acquire": "    return 1;\n",
    "__cxa_guard_release": "",
    "__cxa_pure_virtual": """    fprintf(stderr, "[port] a pure virtual function was called\\n");
    abort();
""",
    "__cxa_deleted_virtual": """    fprintf(stderr, "[port] a deleted virtual function was called\\n");
    abort();
""",
    "__cxa_atexit": "    return 0;\n",
    "__aeabi_atexit": "    return 0;\n",
    "__aeabi_unwind_cpp_pr0": "    return 0;\n",
    "__aeabi_unwind_cpp_pr1": "    return 0;\n",
    "__aeabi_vec_ctor_nocookie_nocookie": """    int i;
    for (i = 0; i < n; i++) {
        ctor((char *)obj + i * sz, (char *)obj + i * sz);
    }
    return obj;
""",
    "__aeabi_vec_ctor_nocookie_nodtor": """    int i;
    for (i = 0; i < n; i++) {
        ctor((char *)obj + i * sz, (char *)obj + i * sz);
    }
    return obj;
""",
    "__aeabi_vec_delete": """    int i;
    for (i = 0; i < n; i++) {
        dtor((char *)obj + i * sz);
    }
    return 0;
""",
    "__cxa_vec_cctor": """    int i;
    for (i = 0; i < n; i++) {
        ctor((char *)obj + i * sz, (char *)src + i * sz);
    }
    return obj;
""",
    "__cxa_vec_ctor": """    int i;
    for (i = 0; i < n; i++) {
        ctor((char *)obj + i * sz, (char *)obj + i * sz);
    }
    return obj;
""",
    "__cxa_vec_dtor": """    int i;
    for (i = 0; i < n; i++) {
        dtor((char *)obj + i * sz);
    }
    return 0;
""",
    "__cxa_vec_new2": """    void *mem = calloc(n ? n : 1, sz);
    int i;
    for (i = 0; i < n; i++) {
        ctor((char *)mem + i * sz, (char *)mem + i * sz);
    }
    return mem;
""",
    "__cxa_vec_new": """    void *mem = calloc(n ? n : 1, sz);
    int i;
    for (i = 0; i < n; i++) {
        ctor((char *)mem + i * sz, (char *)mem + i * sz);
    }
    return mem;
""",
    "__aeabi_vec_new3": """    void *mem = calloc(n ? n : 1, sz);
    int i;
    (void)pad;
    (void)dtor;
    if (mem == 0) {
        return 0;
    }
    for (i = 0; i < n && ctor; i++) {
        ctor((char *)mem + i * sz);
    }
    return mem;
""",
    "__cxa_vec_new3": """    void *mem = calloc(n ? n : 1, sz);
    int i;
    for (i = 0; i < n; i++) {
        ctor((char *)mem + i * sz, (char *)mem + i * sz);
    }
    return mem;
""",
}

HELPERS = {
    "__ngage_vec_ctor": ("void *",
        "void *obj, int n, int sz, void (*ctor)(void *, void *), void (*dtor)(void *)",
        "obj, n, sz, ctor, dtor"),
    "__aeabi_memcpy": ("void *", "void *dst, void *src, unsigned int n", "dst, src, n"),
    "__aeabi_memcpy2": ("void *", "void *dst, void *src", "dst, src"),
    "__aeabi_memcpy4": ("void *", "void *dst, void *src", "dst, src"),
    "__aeabi_memcpy8": ("void *", "void *dst, void *src", "dst, src"),
    "__aeabi_memmove": ("void *", "void *dst, void *src, unsigned int n", "dst, src, n"),
    "__aeabi_memset": ("void *", "void *dst, int c, unsigned int n", "dst, c, n"),
    "__aeabi_memclr": ("void *", "void *dst, unsigned int n", "dst, n"),
    "__aeabi_memclr4": ("void *", "void *dst", "dst"),
    "__aeabi_memclr8": ("void *", "void *dst", "dst"),
    "__aeabi_idivmod": ("void *", "int n, int d", "n, d"),
    "__aeabi_uidivmod": ("void *", "unsigned int n, unsigned int d, unsigned int *rem, unsigned int *quo",
                         "n, d, rem, quo"),
    "__aeabi_ldivmod": ("void *", "long long n, long long d, long long *rem, long long *quo",
                        "n, d, rem, quo"),
    "__aeabi_uldivmod": ("void *", "unsigned long long n, unsigned long long d, unsigned long long *rem, unsigned long long *quo",
                         "n, d, rem, quo"),
    "__cxa_throw": ("void", "void *exc, void *type, void (*dtor)(void *)", "exc, type, dtor"),
    "__cxa_allocate_exception": ("void *", "unsigned long size", "size"),
    "__cxa_free_exception": ("void", "void *exc", "exc"),
    "__cxa_begin_catch": ("void *", "void *exc", "exc"),
    "__cxa_end_catch": ("void", "", ""),
    "__cxa_end_cleanup": ("void", "void *exc", "exc"),
    "__cxa_call_unexpected": ("void", "void *exc", "exc"),
    "__cxa_rethrow": ("void", "void *exc", "exc"),
    "__cxa_guard_acquire": ("int", "void *guard", "guard"),
    "__cxa_guard_release": ("void", "void *guard", "guard"),
    "__cxa_pure_virtual": ("void", "void *self", "self"),
    "__cxa_deleted_virtual": ("void", "void *self", "self"),
    "__cxa_atexit": ("int", "void (*fn)(void *), void *obj, void *dso", "fn, obj, dso"),
    "__aeabi_atexit": ("int", "void (*fn)(void *), void *obj", "fn, obj"),
    "__aeabi_unwind_cpp_pr0": ("void", "void *exc, void *handler", "exc, handler"),
    "__aeabi_unwind_cpp_pr1": ("void", "void *exc, void *handler, void *dso", "exc, handler, dso"),
    "__aeabi_vec_ctor_nocookie_nocookie": ("void *", "void *obj, int n, int sz, void (*ctor)(void *, void *)",
                                           "obj, n, sz, ctor"),
    "__aeabi_vec_ctor_nocookie_nodtor": ("void *", "void *obj, int n, int sz, void (*ctor)(void *, void *)",
                                         "obj, n, sz, ctor"),
    "__aeabi_vec_delete": ("void", "void *obj, int n, int sz, void (*dtor)(void *)",
                           "obj, n, sz, dtor"),
    "__cxa_vec_cctor": ("void *", "void *obj, void *src, int n, int sz, void (*ctor)(void *, void *), void (*dtor)(void *)",
                        "obj, n, sz, ctor, dtor"),
    "__cxa_vec_ctor": ("void *", "void *obj, int n, int sz, void (*ctor)(void *, void *)",
                       "obj, n, sz, ctor"),
    "__cxa_vec_dtor": ("void *", "void *obj, int n, int sz, void (*dtor)(void *)",
                       "obj, n, sz, dtor"),
    "__cxa_vec_new2": ("void *", "int n, int sz, void (*ctor)(void *, void *), void (*dtor)(void *)",
                       "n, sz, ctor, dtor"),
    "__cxa_vec_new": ("void *", "int n, int sz, void (*ctor)(void *, void *)", "n, sz, ctor"),
    "__aeabi_vec_new3": ("void *", "unsigned int n, unsigned int sz, unsigned int pad, void (*ctor)(void *), void (*dtor)(void *), void *(*alloc)(unsigned int), void (*dealloc)(void *)",
                         "n, sz, pad, ctor, dtor, alloc, dealloc"),
    "__cxa_vec_new3": ("void *", "int n, int sz, void (*ctor)(void *, void *), void (*dtor)(void *), void *cookie",
                       "n, sz, ctor, dtor, cookie"),
    # The double precision floating point helpers.
    "__aeabi_dadd": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_dsub": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_dmul": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_ddiv": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_dneg": ("void *", "void *a", "a"),
    "__aeabi_drsub": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_d2f": ("void *", "void *a", "a"),
    "__aeabi_f2d": ("void *", "void *a", "a"),
    "__aeabi_d2iz": ("void *", "void *a", "a"),
    "__aeabi_d2lz": ("void *", "void *a", "a"),
    "__aeabi_d2uiz": ("void *", "void *a", "a"),
    "__aeabi_d2ulz": ("void *", "void *a", "a"),
    "__aeabi_f2iz": ("void *", "void *a", "a"),
    "__aeabi_f2lz": ("void *", "void *a", "a"),
    "__aeabi_f2uiz": ("void *", "void *a", "a"),
    "__aeabi_f2ulz": ("void *", "void *a", "a"),
    "__aeabi_i2d": ("void *", "void *a", "a"),
    "__aeabi_i2f": ("void *", "void *a", "a"),
    "__aeabi_l2d": ("void *", "void *a", "a"),
    "__aeabi_l2f": ("void *", "void *a", "a"),
    "__aeabi_ui2d": ("void *", "void *a", "a"),
    "__aeabi_ui2f": ("void *", "void *a", "a"),
    "__aeabi_ul2d": ("void *", "void *a", "a"),
    "__aeabi_ul2f": ("void *", "void *a", "a"),
    "__aeabi_fadd": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_fsub": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_fmul": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_fdiv": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_fneg": ("void *", "void *a", "a"),
    "__aeabi_frsub": ("void *", "void *a, void *b", "a, b"),
    "__aeabi_dcmpeq": ("int", "void *a, void *b", "a, b"),
    "__aeabi_dcmpge": ("int", "void *a, void *b", "a, b"),
    "__aeabi_dcmpgt": ("int", "void *a, void *b", "a, b"),
    "__aeabi_dcmple": ("int", "void *a, void *b", "a, b"),
    "__aeabi_dcmplt": ("int", "void *a, void *b", "a, b"),
    "__aeabi_dcmpun": ("int", "void *a, void *b", "a, b"),
    "__aeabi_fcmpeq": ("int", "void *a, void *b", "a, b"),
    "__aeabi_fcmpge": ("int", "void *a, void *b", "a, b"),
    "__aeabi_fcmpgt": ("int", "void *a, void *b", "a, b"),
    "__aeabi_fcmple": ("int", "void *a, void *b", "a, b"),
    "__aeabi_fcmplt": ("int", "void *a, void *b", "a, b"),
    "__aeabi_fcmpun": ("int", "void *a, void *b", "a, b"),
    "__aeabi_cdcmpeq": ("int", "void *a, void *b", "a, b"),
    "__aeabi_cdcmple": ("int", "void *a, void *b", "a, b"),
    "__aeabi_cdrcmple": ("int", "void *a, void *b", "a, b"),
    "__aeabi_cfcmpeq": ("int", "void *a, void *b", "a, b"),
    "__aeabi_cfcmple": ("int", "void *a, void *b", "a, b"),
    "__aeabi_cfrcmple": ("int", "void *a, void *b", "a, b"),
}

# The ordinals the game imports, per library.
USED = {
    "dfpaeabi": [1, 2, 3, 4, 5, 6, 7, 8, 12, 20, 24, 25, 27, 29, 36, 37, 39, 40, 41, 42, 45, 46, 48],
    "drtaeabi": [135, 139, 143, 144, 146, 147, 149, 152, 155, 158, 159, 167, 168,
                 177, 180, 182, 183, 184, 187, 188, 189, 191, 192, 194, 198, 200,
                 204, 206],
}

# The game's dfpaeabi is the N-Gage SDK's own runtime, whose export
# order is not the ROM's, so the mapping is established from the call
# sites instead:
#
#   8  __cxa_throw             (exception, type info, destructor)
#   41 __cxa_allocate_exception (size)
#   3, 27, 29  three argument copies
#   4  a four argument copy
#   40 (object, function) - a destructor registration
#
# Everything else is left to the signature based guess below.
# The game's own ARM C++ runtime is not the ROM's, so the reference
# export list does not apply to it.  These were identified from the
# way the corpus calls them: the shape of the arguments says which
# helper it is.
DRTAEABI_OVERRIDE = {
    # (object, source, count, size, constructor, destructor)
    135: "__cxa_vec_cctor",
    # (object, count, size, constructor, destructor)
    143: "__ngage_vec_ctor",
    # (object, count, size, constructor)
    144: "__aeabi_vec_ctor_nocookie_nodtor",
    # (count, size, constructor, destructor, cookie)
    146: "__aeabi_vec_new3",
    # (exception)
    155: "__cxa_begin_catch",
    # (exception)
    159: "__cxa_end_catch",
    # (function, object)
    198: "__cxa_atexit",
}

DFPAEABI_OVERRIDE = {
    8: "__cxa_throw",
    # The corpus labels this thunk dfpaeabi_ord20, but the import
    # slot it jumps through holds drtaeabi ordinal 135.
    20: "__aeabi_idivmod",
    41: "__cxa_allocate_exception",
    3: "__aeabi_memcpy",
    27: "__aeabi_memmove",
    29: "__aeabi_memcpy",
    4: "__aeabi_memmove",
    40: "__aeabi_atexit",
}

# The dfpaeabi ordinals that are not identified yet.  They are given a
# stub that reports itself, so a crash points straight at the entry.
DFPAEABI_GUESS = {
    1: ("void *", "void *a, void *b", "a, b"),
    2: ("void *", "void *a, void *b", "a, b"),
    5: ("void *", "void *a", "a"),
    6: ("void *", "void *a", "a"),
    7: ("void *", "void *a", "a"),
    12: ("void *", "void *a", "a"),
    20: ("void *", "void *a, void *b", "a, b"),
    24: ("void *", "void *a, void *b", "a, b"),
    25: ("void *", "void *a, void *b", "a, b"),
    36: ("void *", "void *a, void *b", "a, b"),
    37: ("void *", "void *a", "a"),
    39: ("void *", "void *a", "a"),
    42: ("void *", "void *a", "a"),
    45: ("void *", "void *a", "a"),
    46: ("void *", "void *a", "a"),
    48: ("void *", "void *a", "a"),
}


def read_libraries(path):
    libs = collections.defaultdict(list)
    current = None
    with open(path, errors="replace") as fh:
        for line in fh:
            m = re.match(r"LIB\((\S+)\)", line)
            if m:
                current = m.group(1)
                continue
            if line.startswith("EXPORT") and current:
                mm = re.match(r'EXPORT\("(.*)",\s*(\d+)\)', line)
                if mm:
                    libs[current].append(mm.group(1))
    return libs


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    libs = read_libraries(sys.argv[1])
    out = open(sys.argv[2], "w")
    out.write("/* Generated by tools/mkabi.py - do not edit. */\n")
    out.write("/* The ARM C++ ABI helpers the game links against. */\n\n")
    out.write('#include <stdint.h>\n#include <stdio.h>\n')
    out.write('#include <stdlib.h>\n#include <string.h>\n\n')

    missing = []
    for lib, ordinals in USED.items():
        names = libs.get(lib, [])
        for ordinal in ordinals:
            name = (DFPAEABI_OVERRIDE.get(ordinal) if lib == "dfpaeabi"
                    else DRTAEABI_OVERRIDE.get(ordinal))
            if name is None and lib == "dfpaeabi" and ordinal == 1:
                # __aeabi_cfcmple-style flag compare: CF=1 when a <= b.
                # The callers branch directly on the flags, so keep the
                # comparison in the flags and also return the predicate.
                out.write("/* dfpaeabi#1: __aeabi_cfcmple-style float compare */\n")
                out.write("__asm__(\n")
                out.write('".text\\n"\n')
                out.write('".globl dfpaeabi_ord1\\n"\n')
                out.write('".type dfpaeabi_ord1,@function\\n"\n')
                out.write('"dfpaeabi_ord1:\\n"\n')
                out.write('"  movd 4(%esp), %xmm0\\n"\n')
                out.write('"  movd 8(%esp), %xmm1\\n"\n')
                out.write('"  ucomiss %xmm0, %xmm1\\n"\n')
                out.write('"  cmc\\n"\n')
                out.write('"  setb %al\\n"\n')
                out.write('"  movzbl %al, %eax\\n"\n')
                out.write('"  ret\\n"\n')
                out.write('".size dfpaeabi_ord1, .-dfpaeabi_ord1\\n"\n')
                out.write(");\n\n")
                continue
            if name is None and lib == "dfpaeabi":
                spec = DFPAEABI_GUESS.get(ordinal)
                if spec is not None:
                    out.write("/* dfpaeabi#%d: not identified yet */\n" % ordinal)
                    out.write("void *%s_ord%d(%s)\n{\n" % (lib, ordinal, spec[1]))
                    out.write("    fprintf(stderr, \"[port] dfpaeabi#%d called\\n\");\n" % ordinal)
                    out.write("    return 0;\n}\n\n")
                    continue
            if name is None:
                if 1 <= ordinal <= len(names):
                    name = names[ordinal - 1]
                else:
                    missing.append((lib, ordinal))
                    continue
            spec = HELPERS.get(name)
            if spec is None:
                if name and name.startswith("typeinfo for"):
                    # A type information object, not a function: the game
                    # passes it to __cxa_throw.
                    out.write("static char kTypeinfo%s[8];\n" % name.split()[-1])
                    out.write("void *%s_ord%d(void)\n{\n" % (lib, ordinal))
                    out.write("    return kTypeinfo%s;\n}\n\n" % name.split()[-1])
                    continue
                out.write("/* %s#%d: %s */\n" % (lib, ordinal, name))
                out.write("void *%s_ord%d(void)\n{\n" % (lib, ordinal))
                out.write("    fprintf(stderr, \"[port] %s#%d called\\n\");\n" % (lib, ordinal))
                out.write("    return 0;\n}\n\n")
                continue
            ret, params, call = spec
            out.write("void *%s_ord%d(%s)\n{\n" % (lib, ordinal, params))
            body = IMPLEMENT.get(name)
            if body is None:
                out.write("    fprintf(stderr, \"[port] %s#%d (%s) called\\n\");\n"
                          % (lib, ordinal, name))
                out.write("    return 0;\n")
            else:
                out.write(body)
            out.write("}\n\n")
        out.write("\n")
    out.close()
    print("abi glue written; unmapped: %s" % (missing if missing else "none"))
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
