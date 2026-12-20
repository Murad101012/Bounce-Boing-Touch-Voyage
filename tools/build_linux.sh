#!/usr/bin/env bash
# Build Bounce Boing Touch Voyage from a clean clone (Linux x86_64 / ARM).
# Derives all runtime data and lifted C code from game.n-gage + bounce_touch.sisx.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

CC="${CC:-gcc}"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
CFLAGS="${CFLAGS:--O1 -w -ffp-contract=off -fno-math-errno -fno-strict-aliasing -fPIC}"

echo "==> 1/7 Extracting game.n-gage and repairing HGR assets..."
mkdir -p build/ngage-parts build/sis-game
python3 tools/ngage_extract.py game.n-gage build/ngage-parts
python3 tools/sisparse.py build/ngage-parts/part3_Game.sis build/sis-game
python3 tools/repair_hgr.py --sis build/ngage-parts/part3_Game.sis --write build/sis-game

echo "==> 2/7 Merging exclusive Bounce Touch levels and world map..."
python3 tools/merge_bounce_touch.py --sis bounce_touch.sisx --out build/sis-game

echo "==> 3/7 Applying custom branding, worldmap signs, and level overrides..."
cp -a assets/overrides/* build/sis-game/

echo "==> 4/7 Adding Azerbaijani & Uzbek localization and font glyphs..."
python3 tools/add_azerbaijani.py

echo "==> 5/7 Building static ARM32 lifter (armlift)..."
cargo build --manifest-path tools/armlift/Cargo.toml --release
ARMLIFT="$ROOT/tools/armlift/target/release/armlift"

echo "==> 6/7 Rebasing, lifting, and compiling NRenderer16..."
python3 tools/e32_uncompress.py build/sis-game/NRenderer16_2000afc0.dll build/nrenderer-uncompressed.dll
python3 tools/armlift/rebase_e32.py build/nrenderer-uncompressed.dll 0x11000000 build/nrenderer-rebased.dll
rm -rf build/recomp/nrenderer build/recomp/obj-nr
mkdir -p build/recomp/nrenderer build/recomp/obj-nr
"$ARMLIFT" build/nrenderer-rebased.dll --scan-thumb --out build/recomp/nrenderer
sed -i 's/recomp_/nr_recomp_/g' build/recomp/nrenderer/code*.c build/recomp/nrenderer/functions.h
sed 's/recomp_/nr_recomp_/g' build/recomp/nrenderer/entries.c > build/recomp/nrenderer/entries-nr.c
python3 tools/armlift/strip_validation.py --generated build/recomp/nrenderer

export CC CFLAGS ROOT
find build/recomp/nrenderer -maxdepth 1 -name 'code*.c' -print0 | \
  xargs -0 -n1 -P"$JOBS" sh -c '
    src=$1
    obj="$ROOT/build/recomp/obj-nr/$(basename "${src%.c}").o"
    "$CC" $CFLAGS -I"$ROOT/build/recomp/nrenderer" -c "$src" -o "$obj"
  ' sh
"$CC" $CFLAGS -I"$ROOT/build/recomp/nrenderer" -c build/recomp/nrenderer/entries-nr.c -o build/recomp/obj-nr/entries-nr.o

echo "==> 7/7 Lifting and compiling Bounce3D.exe + native harness..."
rm -rf build/recomp/game build/recomp/obj
mkdir -p build/recomp/game build/recomp/obj
SEED_ARGS=""
if [ -f build/extra-seeds.txt ]; then
    SEED_ARGS="--seed-file build/extra-seeds.txt"
fi
# shellcheck disable=SC2086
"$ARMLIFT" build/sis-game/Bounce3D.exe --seed 0x5a240 --scan-thumb $SEED_ARGS --out build/recomp/game
python3 tools/armlift/strip_validation.py --generated build/recomp/game

find build/recomp/game -maxdepth 1 -name 'code*.c' -print0 | \
  xargs -0 -n1 -P"$JOBS" sh -c '
    src=$1
    obj="$ROOT/build/recomp/obj/$(basename "${src%.c}").o"
    "$CC" $CFLAGS -I"$ROOT/build/recomp/game" -c "$src" -o "$obj"
  ' sh
"$CC" $CFLAGS -I"$ROOT/build/recomp/game" -c build/recomp/game/entries.c -o build/recomp/obj/entries.o

SDL_LIBS="$(pkg-config --libs sdl3 2>/dev/null || echo -lSDL3)"
GLES_LIBS="$(pkg-config --libs glesv2 2>/dev/null || echo -lGLESv2)"
# shellcheck disable=SC2086
"$CC" -O2 -w -I"$ROOT/build/recomp/game" tools/armlift/harness.c \
  build/recomp/obj/*.o build/recomp/obj-nr/*.o \
  -lm $SDL_LIBS $GLES_LIBS -o build/recomp/harness

echo "==> DONE! Run the game with:"
echo "    ./build/recomp/harness --hle --run-imports --quiet-imports --budget 2147483647"
