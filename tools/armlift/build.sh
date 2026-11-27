#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
IMAGE=${IMAGE:-"$ROOT/build/sis-game/Bounce3D.exe"}
OUT=${OUT:-"$ROOT/build/recomp/game"}
OBJ=${OBJ:-"$ROOT/build/recomp/obj"}
CC=${CC:-gcc}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}

cd "$ROOT"
cargo build --manifest-path tools/armlift/Cargo.toml --release
rm -rf "$OUT" "$OBJ"
mkdir -p "$OUT" "$OBJ"

ARM_LIFT_ARGS=
[ "${SCAN_THUMB:-0}" = 1 ] && ARM_LIFT_ARGS="$ARM_LIFT_ARGS --scan-thumb"
[ -n "${SEED_FILE:-}" ] && ARM_LIFT_ARGS="$ARM_LIFT_ARGS --seed-file $SEED_FILE"
tools/armlift/target/release/armlift "$IMAGE" --seed 0x5a240 $ARM_LIFT_ARGS --out "$OUT"
python3 tools/armlift/strip_validation.py --generated "$OUT"

CFLAGS="-O1 -w -ffp-contract=off -fno-math-errno -fno-strict-aliasing -fPIC"
export CC CFLAGS OUT OBJ

find "$OUT" -maxdepth 1 -name 'code*.c' -print0 |
  xargs -0 -n1 -P"$JOBS" sh -c '
    src=$1
    obj=$OBJ/$(basename "${src%.c}").o
    "$CC" $CFLAGS -I"$OUT" -c "$src" -o "$obj"
  ' sh

"$CC" $CFLAGS -I"$OUT" -c "$OUT/entries.c" -o "$OBJ/entries.o"
nr_objs=""
if [ -d "$ROOT/build/recomp/obj-nr" ]; then
  nr_objs="$ROOT/build/recomp/obj-nr/*.o"
fi
# shellcheck disable=SC2086
"$CC" -O1 -w -I"$OUT" tools/armlift/harness.c "$OBJ"/*.o $nr_objs -lm \
  $(pkg-config --libs sdl3 2>/dev/null) -o "$ROOT/build/recomp/harness"

for n in 0 1 2 3 4 5 6 7 8 9 10; do
  printf 'import %-2s ' "$n"
  timeout 30 "${PYTHON:-tmp/unicorn-venv/bin/python}" tools/armlift/verify.py \
    --stop-import "$n" | tail -1
done
