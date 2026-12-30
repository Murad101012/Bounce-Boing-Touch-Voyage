#!/usr/bin/env bash
# Run the generated 29F98 loop both ways on a host. Only the callback
# lookup and pump counter are stubbed. This does not measure GPU or FPS.
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p tmp
export TMPDIR="$PWD/tmp"
dir=$(mktemp -d tmp/scene.XXXXXX)
trap 'rm -rf "$dir"' EXIT
obj=build/recomp/host-obj
if [[ ! -s "$obj/code000.o" ]]; then obj=build/recomp/obj; fi
python3 vita/probe_calls.py build/recomp/game/code005.c "$dir/scene.c"
flags=(-O1 -ffp-contract=off -fno-strict-aliasing -DBBV_DIRECT_IMPORTS -Ibuild/recomp/game -Ivita)
gcc "${flags[@]}" -DBBV_SCALAR_SCENE -c "$dir/scene.c" -o "$dir/control.o"
gcc "${flags[@]}" -c "$dir/scene.c" -o "$dir/batch.o"
nm -g --defined-only "$dir/control.o" | awk '{print $3,"old_"$3}' >"$dir/mapping"
objcopy --redefine-syms="$dir/mapping" "$dir/control.o" "$dir/old.o"
objects=()
for file in "$obj"/*.o "$obj-nr"/*.o; do
    if [[ $file != "$obj/code005.o" ]]; then objects+=("$file"); fi
done
gcc -no-pie -O2 -Ibuild/recomp/game -Ivita vita/tools/bench_scene.c "$dir"/{old,batch}.o "${objects[@]}" -lm -o "$dir/bench"
"$dir/bench"
