#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/../.."
obj=build/recomp/obj
if [[ ! -f "$obj/code000.o" ]]; then obj=build/recomp/host-obj; fi
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
game=build/recomp/game
python3 vita/menu_span.py "$game/code008.c" "$dir/code008.c"
sed -n '/^void f_0003D22C(/,/^}/p' "$dir/code008.c" | sed 's/^void f_0003D22C(/void fast(/' >"$dir/menu_test.inc"
python3 vita/fade.py "$game/code004.c" "$dir/code004.c"
sed -n '/^void f_00026300(/,/^}/p' "$dir/code004.c" | sed 's/^void f_00026300(/void fast_width(/' >"$dir/glyph_test.inc"
gcc -O2 -no-pie -Ivita -I"$dir" -I"$game" vita/tools/test_vita_menu.c "$obj"/*.o "$obj-nr"/*.o -o "$dir/test" -lm
"$dir/test"
