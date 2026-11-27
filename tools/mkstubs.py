#!/usr/bin/env python3
"""
Generate the import stubs for the port build.

In the original image an import thunk is

    ldr pc, [pc, #-4]        ; jump through the import address table

and the loader patches the table with the real address.  The decompiler
renders that as a call to the function the table points at, which in the
scaffold is the thunk itself - so the compiled stub calls itself and the
program recurses until the stack runs out.

This script writes a plain "returns zero" body for every one of those
thunks, which is what the port wants until the organ behind it is
implemented.  The stub is written under the same file name, so the
address stays the same and the game's call sites keep working.

Usage:
    tools/mkstubs.py <legacy-dir> <out-dir>
"""
import os
import re
import sys

# The import address table and the thunks that jump through it live at the
# end of the code section.
THUNK_RANGE = (0xC0000, 0x100000)
IMPORT_NAME = re.compile(r"^[A-Za-z0-9_]+_ord\d+$")

# The ordinals the port's organs implement for real.  A stub for one
# of these would shadow the organ's own version, because the stub and
# the organ define the same symbol.
ORGAN_ORDINALS = (
    "runtime_ord", "ngiutil_ord", "ArenaEnv_ord", "BBVdl_ord",
    "libc_ord", "libstdcpp_ord",
)

# The N-Gage runtime: the organ implements the factory and the clock.
RUNTIME_ORDINALS = (
    "libm_ord31", "libm_ord44", "libm_ord146", "libm_ord148",
)

# Platform calls the organ implements for real even though they are not
# in the SDK ordinals above.
PLATFORM_ORDINALS = (
    "euser_ord613",
)

# The SDK's allocator: the organ implements these for real.
ALLOCATOR_ORDINALS = (
    "libpthread_ord1", "libpthread_ord12", "libpthread_ord21",
)

# The ARM C++ runtime's ordinals are provided by the generated glue,
# which knows what each of them is.
ABI_ORDINALS = ("dfpaeabi_ord", "drtaeabi_ord")


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)

    count = 0
    for name in sorted(os.listdir(src)):
        if not name.endswith(".c"):
            continue
        m = re.match(r"^([0-9a-f]+)_(.+)\.c$", name)
        if not m:
            continue
        addr = int(m.group(1), 16)
        symbol = m.group(2)
        if not (THUNK_RANGE[0] <= addr < THUNK_RANGE[1]):
            continue
        if not IMPORT_NAME.match(symbol):
            continue
        if symbol.startswith(ORGAN_ORDINALS):
            continue
        if symbol in RUNTIME_ORDINALS:
            continue
        if symbol in PLATFORM_ORDINALS:
            continue
        if symbol in ALLOCATOR_ORDINALS:
            continue
        if symbol.startswith(ABI_ORDINALS):
            continue
        with open(os.path.join(dst, name), "w") as fh:
            fh.write('#include "legacy.h"\n\n')
            fh.write("/* The import stub of the original image jumps through the\n")
            fh.write(" * import address table; the port fills the table in with the\n")
            fh.write(" * organ that implements it.  Until then it returns zero. */\n")
            fh.write("void *%s(void)\n{\n  return 0;\n}\n" % symbol)
        count += 1

    print(f"import stubs written: {count}")
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
