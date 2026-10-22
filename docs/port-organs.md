# The organs: what the port has to provide

The game's code is already there - 2,057 decompiled functions that all
compile and link.  What the port has to supply is the small number of
things that reach outside the program.  This is the list, in the order
they have to be done.

`make port-link` links the corpus with the organs and reports what is
still missing, so the list stays honest.

## Done

### The N-Gage platform maths (`src/organs/ngage_platform.cpp`)

The nine functions the game imports from `runtime`, `ngiutil` and
`ArenaEnv`, plus the three double precision helpers the game ships in
its own `BBVdl` library.  All of them are float arithmetic or a timer.
See [formats/n-gage2-platform.md](formats/n-gage2-platform.md).

The calling convention is soft float: the game has no floating point
instructions, so a float arrives as its IEEE-754 bit pattern in a
general purpose register and the result travels back the same way.

## To do

### The OS layer - `SysNGI`

The game's own abstraction over Symbian.  Only **17 functions** in the
whole corpus touch the Symbian window API, so this is small:

* the window and the graphics context (`euser` ordinals 2060, 2061, 2082
  and friends),
* the key events (the 82 slot key state array at `app + 0x278`),
* the screen (176x208, RGB565),
* the sound.

Replaced by the SDL2 host in `src/host/`.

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
`FUN_000bd658` around it); the port replaces them.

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
