# The organs: what the port has to provide

The game's code is already there - 2,057 decompiled functions that all
compile and link.  What the port has to supply is the small number of
things that reach outside the program.  This is the list, in the order
they have to be done.

`make port-link` links the corpus with the organs and reports what is
still missing, so the list stays honest.

## Current boot status

The latest harness run reaches the splash-screen texture lookups and then
crashes while constructing animation-property vector elements
(`FUN_000ce844` via `FUN_000d5d20`).  The next milestone is
`FUN_0004e37c` setting the loader-ready byte at manager `+0x9b`.
[porting-playbook.md](porting-playbook.md) has the current stack, the
constructor/vector mismatch behind it, and the debug recipe.

## Done

### The N-Gage platform maths (`src/organs/ngage_platform.cpp`)

The nine functions the game imports from `runtime`, `ngiutil` and
`ArenaEnv`, plus the three double precision helpers the game ships in
its own `BBVdl` library.  All of them are float arithmetic or
float-to-integer conversion; there is no platform timer.
See [formats/n-gage2-platform.md](formats/n-gage2-platform.md).

The calling convention is soft float: the game has no floating point
instructions, so a float arrives as its IEEE-754 bit pattern in a
general purpose register and the result travels back the same way.

### The plugin subsystem - the file system (`src/organs/nga_plugin.cpp`)

The game reaches its file system through a plugin: the game's own
loader (`FUN_0009a958`) asks the SDK's loader for the file manager
(factory interface id `0x1000301`), wraps the object the factory
returns, and then talks to that wrapper.

The SDK's loader and the plugin libraries are protected, so the port
replaces both.  The interface turned out to be:

* the **plugin's** descriptor is a table of function pointers, and the
  game's wrapper forwards its own slots into it - wrapper slot *n*
  reaches descriptor slot *n* for *n* = 5 to 19 and 21 to 23;
* wrapper slot 20 is "open the file": it asks the descriptor for the
  file's size, then for the file, and builds the game's own stream
  object around it;
* the file object the descriptor returns has its own table.  The game
  uses three of its slots: `0x04` releases the file, `0x38` reads from
  it and `0x4c` asks for its size.  The port's file table therefore
  has the reader at index 14 and the size at index 19, not at 15 and
  20;
* wrapper slot 20 is a real method in the game image, not one of the
  tiny forwarding stubs.  It asks the descriptor for the size and then
  for the file, and the SDK's own next step wraps the file in a stream
  (`FUN_000bd8ce`, protected and not decompilable).  The port currently
  returns the file object itself; the stream wrapper remains to be
  replaced.

So the organ serves:

| descriptor slot | what the port does |
| --- | --- |
| 17 (`0x44`) | the file's size |
| 20 (`0x50`) | open the file, return a file object |
| 5 (`0x14`) | the asset directory |

The wrapper's forwarding stubs are four to ten bytes long and the
decompiler folded them into the function before them, so the corpus
has no file for them.  `tools/mkforwarders.py` writes them from the
original image's own code.  It only emits functions that end in a
tail branch: wrapper slot 20 contains calls and real work, and
overwriting it with a stub broke file opening.

### The vtables and the game's globals (`tools/mkglobals.py`)

The corpus refers to the original image's globals by name: `DAT_xxx`
for the words the decompiler could not name and `PTR_xxx` for the
vtables.  The port compiles the corpus from source, so those names
need real definitions:

* a **vtable** is an array of the port's own functions - the original
  table held the original image's addresses;
* a **`DAT_` in the data section** is one of the game's own variables
  and keeps its initial value;
* a **`DAT_` in the code section** is a blob the code section holds -
  a string, most of the time - so the port copies the code section
  whole and points the name at the right offset.

The code section also holds tables of function pointers that the
decompiler named as `DAT_` rather than as vtables.  The port copies
the code section into a writable array and patches those tables with
the port's own addresses at startup (`port_patch_text_data`).

### The C library (`src/organs/ngage_libc.cpp`)

The game reaches the phone's libc through ordinals.  The phone shipped
its own libc, so the reference export list does not apply; the
ordinals were identified from the way the corpus calls them.

| ordinal | function | how it was identified |
| --- | --- | --- |
| 31 | memcpy | four arguments, the last a flag |
| 182 | strchr | a string and a character |
| 185 | strtok | a string, separators, then a null pointer |
| 187 | fread | a file, a size and a count (probably `strtol`; see below) |
| 193 | UTF-16 `sprintf` | a 16-bit buffer, a size, a 16-bit format and a value |
| 216 | malloc | one size |
| 221, 232 | rand, random | a byte with no arguments |
| 239 | usleep | a delay in microseconds |
| 248 | UTF-16 `strcat` | a 16-bit destination and source |
| 259 | UTF-16 `strcpy` | a 16-bit destination and source |
| 270 | UTF-16 `strlen` | a 16-bit string, returns its length |
| 348 | fclose | a file |
| 349 | fopen | a path and a mode |
| 350 | fprintf | a file, a format and a value |
| 352 | free | releases a buffer |

The corpus also reaches sixteen of these through thunks the
decompiler could not resolve - they jump through the import address
table, and the decompiler emitted a body that calls address 0xdd.  The
organ provides the real functions under those names.

One thunk is not what its neighbour suggests.  The image's import
layout puts `thunk_EXT_FUN_00000168` next to ord 352 (`free`), but every
use of it asks for the length of a C string: the result is compared
with a buffer size, added to a pointer, or passed as a copy length.  It
is `strlen`, and the organ implements it as `strlen`; ord 352 remains
`free`.  The corpus also calls `libc_ord352()` with no arguments at the
places where it frees a pooled string, which is a separate lost-argument
defect and is still open.

The game's strings are Symbian UTF-16, not narrow C strings.  The
path formatter at `DAT_0006a124` is the bytes `25 00 73 00` (`"%s"`),
and the destination is a 16-bit buffer.  `libc_ord193`, `248` and
`259` therefore use 16-bit units; Linux `wchar_t` cannot stand in
because it is 32-bit here.  `libc_ord270` returns the length of a
16-bit string.  `libc_ord187` is still the one doubtful mapping: its
call sites pass `(string, 0, 10)`, which looks like `strtol`, but a
thunk also calls the same ordinal with a character argument, so the
thunk's own ordinal needs checking before that one is switched.

### The SDK's object constructors

`FUN_00064d78` and `FUN_00064d8c` initialise the object the caller
has in `r0` and return `r0` unchanged.  The decompiler could not see
that `r0` survives the call, so at all 121 call sites it read the
return value as a fresh allocation and dropped the argument.

The port gives the object out instead: the organ allocates it, and
the call sites that passed one are rewritten to read the result.  The
vtable is set by the caller anyway, so nothing else changes.

That covers the call sites that build a new object.  It does not
cover the callers that pass *their own* object on: the decompiler
gave those functions no parameter at all, so the object they receive
is garbage.  `tools/fixctors.py` repairs the ones whose first
parameter did survive, by reading the machine code - where nothing
writes `r0` between the function's entry and the constructor call,
the constructor is being handed the caller's own `r0`, and the
function has to use its parameter.

**Current gap.**  Some constructors that the port treats as allocating
are called by the ARM vector helper `drtaeabi#146` (`__aeabi_vec_new3`)
as if they were in-place element constructors.  `FUN_000ce750` is the
current example: it allocates through the port's `FUN_00064d78` and
returns the new object, while the vector helper calls it once per element
and discards the result.  The vector elements are therefore uninitialised,
which crashes the animation-property copy in `FUN_000ce844`.  See the
playbook before changing this; the two constructor conventions have to be
separated deliberately.

### The ARM C++ runtime

The game links the N-Gage's own build of the ARM C++ runtime, which
is **not** the ROM's, so the reference export list does not apply to
it either.  The ordinals were identified from the shape of the
arguments the corpus passes:

| ordinal | helper | arguments |
| --- | --- | --- |
| 135 | `__cxa_vec_cctor` | object, source, count, size, constructor, destructor |
| 143 | `__aeabi_vec_ctor_nocookie_nocookie` | object, count, size, constructor, destructor |
| 144 | `__aeabi_vec_ctor_nocookie_nodtor` | object, count, size, constructor |
| 146 | `__aeabi_vec_new3` | count, element size, padding, constructor, destructor, allocator, deallocator |
| 155 | `__cxa_begin_catch` | exception |
| 198 | `__cxa_atexit` | function, object |

The vector constructors are the ones that matter: the game's own
string pool registers its destructor through one of them.  The game
passes the **destructor before the constructor**, the other way round
from the ARM runtime's own helper, and the generator follows the
game.  `drtaeabi#146` also receives only the first four arguments at
some loader call sites, so the generated helper must not depend on the
allocator/deallocator arguments being present.

The generated glue only took effect once the port build stopped
regenerating the corpus' own stubs for these ordinals: the stubs and
the glue define the same symbols, and the stubs were winning.

### The SDK's allocator

The game reaches the SDK's allocator through `libpthread` ordinals:
ordinal 21 allocates and clears, ordinal 12 allocates, ordinal 1
frees.  The port provides all three; the rest of the ordinals keep
the corpus' own stubs.

### The C++ standard library

The game was built against Symbian's STLport, which it reaches through
seven `libstdcpp` ordinals.  The host's libstdc++ offers the same API,
so the organ is a thin shim rather than a re-implementation.

## To do

### The OS layer - `SysNGI`

The game's own abstraction over Symbian.  Only **17 functions** in the
whole corpus touch the Symbian window API, so this is small:

* the window and the graphics context (`euser` ordinals 2060, 2061, 2082
  and friends),
* the key events (the 82 slot key state array at `app + 0x278`),
* the screen (176x208, RGB565),
* the sound.

**Status: not started.**  The current harness uses a dummy renderer that
reports success but draws nothing, plus simplified file/timing stubs, so
the engine can finish loading without a window or GPU.  Replacing these
with the SDL2 host in `src/host/` is the next major phase after the loader
milestone.

### The plugin subsystem

The game reaches two of its organs through **plugins**: it `dlopen`s a
library, `dlsym`s a factory, and asks it for an object by *interface
id*:

```
    FUN_0009a958()
        handle = FUN_000bc7d6(1)                  // dlopen
        (handle->init)()
        factory = FUN_000bc97e(0)                 // dlsym
        factory(0x1000301, &out)                   // create the file system
        out = FUN_000bc5ec(out)                    // wrap it
        FUN_000bc642(out)                         // initialise it
```

The two plugins are `NRenderer16_2000afc0.dll` (the renderer) and
`ngifilemanagerfactory_2000afc0.dll` (the file manager, which is where
the interface id `0x1000301` comes from).  Both ship in the game
package.

**The interface tables are obfuscated.**  The wrapper's virtual methods
are not code but data - a dispatch table that the SDK decodes at run
time - so a drop-in plugin would have to present exactly the same
encoded table.  That is not worth doing.

**The port replaces the whole plugin subsystem instead**: the loader, the
wrapper and the plugin become one hand written class with the same
virtual layout, so the game's call sites keep working while the
implementation is direct.  The semantics of each method come from its
call sites, the same way the maths helpers were recovered.

The interface is COM shaped and the layout is now known exactly:

```
    handle  ->  object  ->  descriptor  ->  descriptor[0]   the initialiser
    object  ->  descriptor  ->  descriptor[1]  ->  [0]      a sub-interface
    object  ->  descriptor  ->  descriptor[5]               the path
    object  ->  descriptor  ->  descriptor[8]               read a file
```

The game's own wrapper forwards its slots 5 to 13 into the descriptor,
so the descriptor *is* the method table.  `src/organs/nga_plugin.cpp`
implements it.

Two of the SDK's functions in the game are protected and do not
decompile at all (`FUN_000bd34e`, the file system's "open" step, and
`FUN_000bd658` around it); the port replaces them.  The wrapper's own
open step (`FUN_000bc6d8`) is a real function, but the decompiler has
no file for it; the port provides it in `src/organs/nga_plugin.cpp`.

### The ARM C++ ABI helpers

The game uses the ARM EABI helpers - `__aeabi_*` and the exception
routines - through the `dfpaeabi` and `drtaeabi` imports: 259 of them.
They are the standard, published ARM EABI list, and on a modern
toolchain they come from libstdc++ and libgcc, so mapping the ordinals
to the C++ names is a mechanical job.  Until that is done the game's
error paths (which throw) call a null pointer.

### The renderer back end - `NRenderer16_2000afc0.dll`

The game logs `"Using custom renderer: NRenderer16_2000afc0.dll"` and
`dlopen`s it at runtime.  That library (594 functions, 82 virtual
methods) then talks to `scppnwdl`, the S60v3 pixel layer.

The port does **not** re-implement it: the game reaches the renderer
through its own `Resources` class (43 virtual methods, the global
`DAT_00400088`, 282 call sites), so only the back end behind that
interface has to change - a direct RGB565 renderer.

### The asset loader - the `Resources` class

`Resources` owns the resources and draws them.  It loads the `.hgr`
scenes and the `.ntx` textures.

The formats are already understood:

* `.ntx` - solved: a 14 byte header, an optional ARGB4444 palette and
  the pixels ([formats/ntx.md](formats/ntx.md)).
* `.hgr` - the header, the texture name table and the start of the
  body are understood ([formats/hgr.md](formats/hgr.md)).

**But the game already contains the scene loader** (`FUN_0008cbac`, about
1900 lines of decompiled C, and it compiles).  The port therefore does
not need a `.hgr` parser: it needs the small reader interface the
loader talks to.

| reader slot | what it does |
| --- | --- |
| +0x18 | read N raw bytes |
| +0x20 | read a u8 |
| +0x30 | read a u32, raw (little endian) |
| +0x34 | read a u32, byte swapped (the file is big endian) |
| +0x38 | read a u16, byte swapped |

The file class underneath the reader is a plain memory buffer: it reads
the whole file into RAM and the reads are `memcpy`s, so it needs no
operating system support at all.  Only the step that *loads* the file
does.

### The file system

The game reads its assets from `\private\2000AFC0\data\`.  The port
maps that to its asset directory.

## How the pieces fit together

```
    the game corpus (2,057 functions, all compiling)
             |
             |  calls
             v
     +-------+--------+     +---------------+     +--------------+
     | the platform   |     | SysNGI        |     | Resources    |
     | maths (done)   |     | -> the SDL2   |     | -> RGB565    |
     +----------------+     |    host       |     | -> the .hgr  |
                            +---------------+     |    and .ntx  |
                                                  |    loaders   |
                                                  +--------------+
```
