# flate -- Symbian E32 "non-standard gzip" decompressor

Symbian E32 images compressed with `compression_type == 0x101f7afc` use a
*non-standard* deflate variant: the code-length alphabet is stored with a
permuted run-length encoding that no standard inflater accepts.

This directory is a thin CLI wrapper around the inflater from
[EKA2L1](https://github.com/EKA2L1/EKA2L1) (`src/emu/common/src/flate.cpp`),
which is GPLv3 licensed.  It is a build-time tool only and is kept separate
from the ported game sources.

Build:

    g++ -std=c++17 -O2 -I. -o flate_tool main.cpp flate.cpp -lz

Usage:

    flate_tool <e32-file> <payload-offset> <uncompressed-size> <output>
