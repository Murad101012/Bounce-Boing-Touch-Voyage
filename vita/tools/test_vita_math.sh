#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
obj=build/recomp/obj
if [[ ! -f "$obj/code000.o" ]]; then obj=build/recomp/host-obj; fi
mkdir -p tmp
dir=$(mktemp -d tmp/math.XXXXXX)
trap 'rm -rf "$dir"' EXIT
wrap=()
for fn in 000D1A7C 000D1AC8 00078808 000D2D28 000D2D84 000781AC 0007795C 000BE154 000D30FC 000CC4DC 000CC4F4 000CC4EC 000CC4FC 000CC50C; do
    wrap+=("-Wl,--wrap=f_$fn")
done
for test in vectors affine vertex dot scene math24; do
    gcc -O2 -DBBV_DOT -ffp-contract=off -no-pie -Ivita -Ibuild/recomp/game "vita/tools/test_vita_$test.c" "$obj"/*.o "$obj-nr"/*.o "${wrap[@]}" -lm -o "$dir/$test"
    "$dir/$test"
done
