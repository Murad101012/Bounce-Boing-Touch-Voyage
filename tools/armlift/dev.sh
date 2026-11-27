#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
OUT=${OUT:-"$ROOT/build/recomp/game"}
OBJ=${OBJ:-"$ROOT/build/recomp/obj"}
CC=${CC:-gcc}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}
CFLAGS=${CFLAGS:-"-O1 -w -ffp-contract=off -fno-math-errno -fno-strict-aliasing -fPIC"}
HARNESS="$ROOT/build/recomp/harness"

usage() {
    printf '%s\n' \
        "usage: $0 clean|instrument|relink|check-loader|trace|verify" \
        "" \
        "  clean         full regenerate, compile, link and import verify" \
        "  instrument    add loader debug prints, then relink" \
        "  relink        compile changed generated C and relink the harness" \
        "  check-loader run the loader with assertions (default budget 2M)" \
        "  trace        capture an HLE/function trace (default budget 500k)" \
        "  verify       run the Unicorn differential checks for imports 0..10" \
        "" \
        "environment: OUT OBJ CC JOBS CFLAGS BUDGET LOG TIMEOUT PYTHON"
}

compile_changed() {
    python3 "$ROOT/tools/armlift/strip_validation.py" --generated "$OUT"
    mkdir -p "$OBJ"
    changed="$ROOT/tmp/dev-changed.$$"
    : > "$changed"
    find "$OUT" -maxdepth 1 -name 'code*.c' -print | while IFS= read -r src; do
        obj="$OBJ/$(basename "${src%.c}").o"
        if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ]; then
            printf '%s\n' "$src" >> "$changed"
        fi
    done
    if [ -s "$changed" ]; then
        printf 'compiling %s changed file(s)\n' "$(wc -l < "$changed" | tr -d ' ')"
        CC="$CC" CFLAGS="$CFLAGS" OUT="$OUT" OBJ="$OBJ" \
            xargs -r -n1 -P"$JOBS" sh -c 'src=$1; obj="$OBJ/$(basename "${src%.c}").o"; "$CC" $CFLAGS -I"$OUT" -c "$src" -o "$obj"' sh < "$changed"
    else
        printf 'compiling 0 changed code files\n'
    fi
    rm -f "$changed"
    if [ ! -f "$OBJ/entries.o" ] || [ "$OUT/entries.c" -nt "$OBJ/entries.o" ]; then
        CC="$CC" CFLAGS="$CFLAGS" OUT="$OUT" OBJ="$OBJ" \
            sh -c '"$CC" $CFLAGS -I"$OUT" -c "$OUT/entries.c" -o "$OBJ/entries.o"'
    fi
}

run_instrument() {
    python3 "$ROOT/tools/armlift/instrument.py" --generated "$OUT"
    relink
}

relink() {
    compile_changed
    nr_objs=""
    if [ -d "$ROOT/build/recomp/obj-nr" ]; then
        nr_objs="$ROOT/build/recomp/obj-nr/*.o"
    fi
    # shellcheck disable=SC2086
    "$CC" -O2 -w -I"$OUT" "$ROOT/tools/armlift/harness.c" "$OBJ"/*.o $nr_objs -lm $(pkg-config --libs sdl3 2>/dev/null) $(pkg-config --libs glesv2 2>/dev/null || echo -lGLESv2) -o "$HARNESS"
    printf 'linked %s\n' "$HARNESS"
}

run_check_loader() {
    relink
    budget=${BUDGET:-2000000}
    log=${LOG:-"$ROOT/tmp/dev-loader.log"}
    set +e
    HLE_FN_TRACE=1 HLE_RENDERER_TRACE=1 timeout "${TIMEOUT:-180}" \
        "$HARNESS" --hle --run-imports --budget "$budget" >"$log" 2>&1
    rc=$?
    set -e
    printf '\nlast lines of %s (exit %s):\n' "$log" "$rc"
    tail -n 24 "$log"
    fail=0
    if grep -q 'fault pc=' "$log"; then
        printf 'check-loader: FAIL (fault)\n'
        fail=1
    fi
    if grep -q 'BCE3A ret=' "$log" && ! grep -q 'BCE3A ret=0x00000020' "$log"; then
        printf 'check-loader: FAIL (BCE3A is not 0x20)\n'
        fail=1
    fi
    if grep -q 'BCF74 ret=' "$log" && ! grep -q 'BCF74 ret=0x00000020' "$log"; then
        printf 'check-loader: FAIL (BCF74 is not 0x20)\n'
        fail=1
    fi
    if ! grep -q 'fn vfunc6/load' "$log"; then
        printf 'check-loader: FAIL (vfunc6/load not reached)\n'
        fail=1
    fi
    if [ "$fail" -eq 0 ]; then
        printf 'check-loader: PASS\n'
        return 0
    fi
    return 1
}

run_trace() {
    relink
    budget=${BUDGET:-500000}
    log=${LOG:-"$ROOT/tmp/dev-trace.log"}
    set +e
    HLE_TRACE=1 HLE_FN_TRACE=1 HLE_CALLBACK_TRACE=1 HLE_RENDERER_TRACE=1 \
        timeout "${TIMEOUT:-180}" "$HARNESS" --hle --run-imports --budget "$budget" >"$log" 2>&1
    rc=$?
    set -e
    printf 'trace: %s (exit %s)\n' "$log" "$rc"
}

run_verify() {
    for n in 0 1 2 3 4 5 6 7 8 9 10; do
        printf 'import %-2s ' "$n"
        timeout 30 "${PYTHON:-tmp/unicorn-venv/bin/python}" tools/armlift/verify.py \
            --stop-import "$n" | tail -1
    done
}

cmd=${1:-check-loader}
[ $# -gt 0 ] && shift

case "$cmd" in
    clean)
        if [ -z "${SEED_FILE+x}" ] && [ -f "$ROOT/build/extra-seeds.txt" ]; then
            SEED_FILE=build/extra-seeds.txt
            export SEED_FILE
        fi
        if [ -z "${SCAN_THUMB+x}" ]; then
            SCAN_THUMB=1
            export SCAN_THUMB
        fi
        "$ROOT/tools/armlift/build.sh"
        ;;
    instrument) run_instrument ;;
    relink) relink ;;
    check-loader) run_check_loader ;;
    trace) run_trace ;;
    verify) run_verify ;;
    -h|--help|help) usage ;;
    *) usage; exit 2 ;;
esac
