# The port surface

Everything the game needs from the outside world.  This is the checklist
the port has to satisfy, and it comes straight out of the game's E32
import table - not from guesswork.

Regenerate with:

    make legacy-link
    python3 tools/port_surface.py build/sis-game/Bounce3D.exe \
        build/elf/Bounce3D.symbols.h

```
Imported functions, by DLL
=========================
  ArenaEnv         2  1 2
  BBVdl            3  1 3 4
  dfpaeabi        23  1 2 3 4 5 6 7 8 12 20 24 25 27 29 36 37 39 40 41 42 45 46 48
  drtaeabi       231  135 139 143 144 146 147 149 152 155 158 159 167 168 177 180 182 183 184 187 188 189 191 192 194 198 200 204 206 524411 524415 524416
  drtrvct2_2       5  28 44 49 51 60
  euser           10  196 585 613 641 650 669 1360 2060 2061 2082
  libc            49  2 31 57 72 75 81 90 92 98 113 182 185 187 191 193 216 219 221 232 239 248 259 270 271 272 340 341 346 348 349 350 352 358 361 364 371 378 380 384 390 397 401 402 413 440 444 448 457 489
  libm            16  4 23 31 32 33 44 59 67 75 76 122 141 142 145 146 148
  libpthread      11  1 7 12 21 24 26 28 29 32 35 45
  libstdcpp        7  450 453 610 986 988 990 992
  libz             1  5
  ngiutil          3  13 14 17
  runtime          4  9 10 11 12
  TOTAL          365

Loader supplied data symbols: 17
Data symbols referenced by the corpus: 0
Function symbols referenced: 1749
```

## What each group means

| group | count | what the port has to do |
| --- | --- | --- |
| `runtime` | 4 | four N-Gage platform maths/timing helpers - see [formats/n-gage2-platform.md](formats/n-gage2-platform.md) |
| `ngiutil` | 3 | three more N-Gage platform float helpers |
| `ArenaEnv` | 2 | two more N-Gage platform float helpers (not the online client) |
| `BBVdl` | 3 | the game's own helper DLL, shipped in the package |
| `euser` | 10 | Symbian: the window, the key events and the graphics context |
| `libc` | 49 | the C library |
| `libm` | 16 | the maths library |
| `libstdcpp` | 7 | the C++ runtime |
| `dfpaeabi` / `drtaeabi` / `drtrvct2_2` | 259 | the ARM C++ ABI helpers |
| `libpthread` | 11 | threads |
| `libz` | 1 | zlib, for the compressed assets |

The 231 `drtaeabi` entries are the ARM C++ ABI (`__aeabi_*`). The five
`drtrvct2_2` entries are mostly ARM runtime helpers; ordinal 28 is
`__ARM_switch8`, which dispatches through a byte table next to its return
address and is implemented in the recompilation harness. On a modern toolchain
these are provided by libstdc++ and libgcc, so they need no work in the native
port.

The `runtime`/`ngiutil`/`ArenaEnv` nine are the only genuinely
N-Gage-specific code, and all of them are float arithmetic plus a tick
timer, so they are reimplemented in `src/nga/`.

## Data symbols

The corpus refers to 17 loader supplied data symbols (`thunk_EXT_FUN_*`).
They are the addresses the Symbian loader would have patched: the game's
own globals plus the platform's.

## The scaffold

`make legacy` turns the 2,057 function corpus into a compilable C
project.  All 2,057 files now compile, and `make legacy-link` links them
into `build/legacy.elf` with a single unresolved symbol
(`_stack_chk_fail_local`, the stack protector helper).
