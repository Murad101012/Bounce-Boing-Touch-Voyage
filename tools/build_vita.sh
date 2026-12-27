#!/usr/bin/env bash
# Build the Vita target from the same portable C that the desktop host uses.
set -euo pipefail
cd "$(dirname "$0")/.."
export VITASDK="${VITASDK:-/usr/local/vitasdk}"
export PATH="$VITASDK/bin:$PATH"
FLUXGL="${FLUXGL:-$HOME/FluxGL}"
JOBS="${JOBS:-4}"
out=build/vita
game=build/recomp/game
nr=build/recomp/nrenderer
mkdir -p "$out" tmp
export TMPDIR="$PWD/tmp"
for cmd in arm-vita-eabi-gcc arm-vita-eabi-nm arm-vita-eabi-size arm-vita-eabi-strip vita-elf-create vita-make-fself vita-mksfoex vita-pack-vpk python3; do
    command -v "$cmd" >/dev/null || { echo "Missing tool: $cmd" >&2; exit 1; }
done
for path in game.n-gage build/ngage-parts/part3_Game.sis build/nrenderer-rebased.dll \
    "$game"/{code000.c,entries.c,recomp.h,functions.h,image.txt,text.bin,data.bin,imports.tsv} \
    "$nr"/{code000.c,entries-nr.c,recomp.h,functions.h,imports.tsv} \
    "$FLUXGL"/{libvitaGL.a,source/vitaGL.h,COPYING,COPYING.LESSER,CREDITS.md,VITARENDER-UNLICENSE.txt}; do
    [[ -s "$path" ]] || { echo "Missing input: $path (see docs/vita.md)" >&2; exit 1; }
done
flux_revision=2f7faaa1be16845b3f42d87e174d96d9c85572c1
if [[ -e "$FLUXGL/.git" && $(git -C "$FLUXGL" rev-parse HEAD) != "$flux_revision" ]]; then
    echo "Expected FluxGL v1.2.0-beta-test ($flux_revision)" >&2
    exit 1
fi
arm-vita-eabi-nm "$FLUXGL/libvitaGL.a" | grep ' T vglGetFrameProfile$' >/dev/null || {
    echo "Rebuild the v1.2.0-beta-test archive (see docs/vita.md)" >&2
    exit 1
}
python3 tools/armlift/vita_index.py "$out/ngage_index.h"
python3 tools/armlift/vita_ru.py "$out/ru_strings.h"
flags=(-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -ffp-contract=off -fno-math-errno -fno-strict-aliasing)
objects=()
compile_image() {
    local src=$1 dir=$2 entry=$3 file obj
    local -a pending=()
    mkdir -p "$dir"
    for file in "$src"/code*.c "$src/$entry.c"; do
        if [[ $file == "$game/code004.c" ]]; then
            objects+=("$out/fade.o")
            continue
        fi
        obj="$dir/$(basename "${file%.c}").o"
        objects+=("$obj")
        if [[ ! -s $obj || $file -nt $obj || $src/recomp.h -nt $obj || $src/functions.h -nt $obj || ${REBUILD:-0} == 1 ]]; then
            pending+=("$file")
        fi
    done
    echo "$src: ${#pending[@]} objects to compile"
    if (( ${#pending[@]} )); then
        printf '%s\0' "${pending[@]}" | xargs -0 -P "$JOBS" -n1 bash -ec '
            dir=$1
            file=${!#}
            obj="$dir/$(basename "${file%.c}").o"
            arm-vita-eabi-gcc -O3 -w "${@:2:$#-2}" -I"$(dirname "$file")" -c "$file" -o "$obj.tmp"
            mv "$obj.tmp" "$obj"
        ' bash "$dir" "${flags[@]}"
    fi
}
# Transform a private copy. Desktop and generated sources remain unchanged.
python3 vita/fade.py "$game/code004.c" "$out/code004.c"
arm-vita-eabi-gcc -O2 -w "${flags[@]}" -I"$game" -Ivita -c "$out/code004.c" -o "$out/fade.o.tmp"
mv "$out/fade.o.tmp" "$out/fade.o"
compile_image "$nr" build/recomp/vita-obj-nr entries-nr
compile_image "$game" build/recomp/vita-obj entries
for src in vita/{platform,audio,ngage,ru,fast_math}.c tools/armlift/harness.c; do
    obj="$out/$(basename "${src%.c}").o"
    arm-vita-eabi-gcc -O2 -DNGA_RU "${flags[@]}" -Ivita -Ivita/include -I"$FLUXGL/source" \
        -I"$out" -I"$game" -c "$src" -o "$obj"
    objects+=("$obj")
done
# Only accelerate direct calls. Resumes still use the generated functions.
wrap=()
for fn in 0007795C 000BE154 000D30FC 000CC4DC 000CC4F4 000CC4EC 000CC4FC 000CC50C; do
    wrap+=("-Wl,--wrap=f_$fn")
done
arm-vita-eabi-gcc "${wrap[@]}" -Wl,-q,-T,vita/segments.ld "${flags[@]}" "${objects[@]}" \
    -Wl,--start-group "$FLUXGL/libvitaGL.a" -lz -lstdc++ -lc -lm -lmathneon -lvitashark \
    -lSceShaccCgExt -ltaihen_stub -lSceShaccCg_stub -lSceKernelDmacMgr_stub \
    -lSceGxm_stub -lSceCommonDialog_stub -lSceAppMgr_stub -lSceDisplay_stub \
    -lSceCtrl_stub -lSceTouch_stub -lSceAudio_stub -Wl,--end-group -o "$out/bounce.elf"
arm-vita-eabi-size "$out/bounce.elf"
arm-vita-eabi-strip --strip-debug "$out/bounce.elf"
vita-elf-create "$out/bounce.elf" "$out/bounce.velf"
vita-make-fself -c "$out/bounce.velf" "$out/eboot.bin"
vita-mksfoex -s TITLE_ID=LKBB00001 -s APP_VER=00.06 "Bounce Boing Voyage" "$out/param.sfo"
vpk="$out/Bounce-Boing-Touch-Voyage-Vita-0.06.vpk"
art=()
art_dir="${VITA_ART_DIR:-vita/sce_sys}"
with_art=0
for file in icon0.png pic0.png livearea/contents/{bg0.png,startup.png}; do
    if [[ -s "$art_dir/$file" ]]; then
        art+=(-a "$art_dir/$file=sce_sys/$file")
    fi
done
if (( ${#art[@]} == 8 )); then  # four -a and path pairs
    with_art=1
    art+=(-a "vita/sce_sys/livearea/contents/template.xml=sce_sys/livearea/contents/template.xml")
elif (( ${#art[@]} != 0 )); then
    echo "Incomplete Vita artwork in $art_dir (see docs/vita.md)" >&2
    exit 1
else
    echo "Missing LiveArea artwork in $art_dir" >&2; exit 1
fi
art+=(-a "vita/ru/DejaVu-LICENSE.txt=licenses/DejaVu-LICENSE.txt")
for file in COPYING COPYING.LESSER CREDITS.md VITARENDER-UNLICENSE.txt; do
    art+=(-a "$FLUXGL/$file=licenses/FluxGL/$file")
done
vita-pack-vpk "${art[@]}" -s "$out/param.sfo" -b "$out/eboot.bin" \
    -a "$game/image.txt=runtime/game/image.txt" \
    -a "$game/imports.tsv=runtime/game/imports.tsv" \
    -a "$nr/imports.tsv=runtime/nrenderer/imports.tsv" "$vpk"
python3 - "$vpk" "$with_art" <<'PY'
import struct, sys, zipfile
from xml.etree import ElementTree as ET
with zipfile.ZipFile(sys.argv[1]) as z:
    expected = {"eboot.bin", "sce_sys/param.sfo", "runtime/game/image.txt",
                "runtime/game/imports.tsv", "runtime/nrenderer/imports.tsv"}
    area = "sce_sys/livearea/contents/"
    images = {"sce_sys/icon0.png": (128,128), "sce_sys/pic0.png": (960,544),
              area+"bg0.png": (840,500), area+"startup.png": (280,158)}
    expected.add("licenses/DejaVu-LICENSE.txt")
    expected.update("licenses/FluxGL/"+p for p in ("COPYING", "COPYING.LESSER", "CREDITS.md", "VITARENDER-UNLICENSE.txt"))
    if sys.argv[2] == "1":
        expected.update(images)
        expected.add(area+"template.xml")
        xml = ET.fromstring(z.read(area+"template.xml"))
        if xml.findtext("livearea-background/image") != "bg0.png" or xml.findtext("gate/startup-image") != "startup.png":
            raise SystemExit("Broken LiveArea links")
        for path, dims in images.items():
            if struct.unpack(">IIBB", z.read(path)[16:26]) != (*dims, 8, 3):
                raise SystemExit("Unexpected indexed PNG header: "+path)
    if b"00.06" not in z.read("sce_sys/param.sfo"):
        raise SystemExit("Unexpected version")
    if z.testzip() or {p.filename for p in z.infolist() if not p.is_dir()} != expected:
        raise SystemExit("Unexpected VPK contents")
    if b"LKBB00001" not in z.read("sce_sys/param.sfo") or z.read("eboot.bin")[:4] != b"SCE\0":
        raise SystemExit("Invalid SFO or SELF")
print("Verified", sys.argv[1])
PY
