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
python3 vita/prepare.py "$out/runtime"
export TMPDIR="$PWD/tmp"
for cmd in git arm-vita-eabi-gcc arm-vita-eabi-nm arm-vita-eabi-size arm-vita-eabi-strip vita-elf-create vita-make-fself vita-mksfoex vita-pack-vpk python3; do
    command -v "$cmd" >/dev/null || { echo "Missing tool: $cmd" >&2; exit 1; }
done
for path in game.n-gage build/ngage-parts/part3_Game.sis build/nrenderer-rebased.dll \
    "$game"/{code000.c,entries.c,recomp.h,functions.h,image.txt,text.bin,data.bin,imports.tsv} \
    "$nr"/{code000.c,entries-nr.c,recomp.h,functions.h,imports.tsv} \
    "$FLUXGL"/{libvitaGL.a,source/vitaGL.h,COPYING,COPYING.LESSER,CREDITS.md,VITARENDER-UNLICENSE.txt}; do
    [[ -s "$path" ]] || { echo "Missing input: $path (see vita/README.md)" >&2; exit 1; }
done
flux_revision=2f7faaa1be16845b3f42d87e174d96d9c85572c1
if [[ -e "$FLUXGL/.git" && $(git -C "$FLUXGL" rev-parse HEAD) != "$flux_revision" ]]; then
    echo "Expected FluxGL v1.2.0-beta-test ($flux_revision)" >&2
    exit 1
fi
arm-vita-eabi-nm "$FLUXGL/libvitaGL.a" | grep ' T vglGetFrameProfile$' >/dev/null || {
    echo "Rebuild the v1.2.0-beta-test archive (see vita/README.md)" >&2
    exit 1
}
python3 vita/tools/vita_index.py "$out/ngage_index.h"
python3 vita/tools/vita_ru.py "$out/ru_strings.h"
python3 vita/tools/vita_ui.py "$out"
flags=(-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -ffp-contract=off -fno-math-errno -fno-strict-aliasing)
objects=()
direct_flags=()
direct_ids=()
if [[ ${BBV_DIRECT:-1} == 1 ]]; then
    direct_flags=(-DBBV_DIRECT_IMPORTS)
    direct_ids=(000CC234 000CC244 000CC2FC 000CC4CC 000CC51C 000CC544 000CC65C)
fi
if [[ ${BBV_STREAM:-1} != 1 ]]; then
    direct_flags+=(-DBBV_NO_STREAM_REPLACE)
fi
if [[ ${BBV_SCENE:-1} != 1 ]]; then direct_flags+=(-DBBV_SCALAR_SCENE); else direct_ids+=(00078808); fi
if [[ ${BBV_COLLISION:-1} == 1 ]]; then direct_flags+=(-DBBV_COLLISION); fi
if [[ ${BBV_MATH24:-1} == 1 ]]; then direct_flags+=(-DBBV_MATH24); fi
profile_flags=()
profile_src=()
if [[ ${BBV_AFFINITY_TEST:-0} == 1 && ${PROFILE:-0} != 1 ]]; then
    echo 'BBV_AFFINITY_TEST requires PROFILE=1' >&2
    exit 2
fi
if [[ ${PROFILE:-0} == 1 ]]; then
    profile_flags=(-DNGA_PROFILE)
    profile_src=(vita/profile.c)
    direct_ids+=(000A6AC0 000A36C0 00029D5C 0009A1FC 00035F44 00082B44 00063E1C 000671F4 00020EA0 00033F7C 00087948 00085044)
fi
# Cache private ARM units separately for each build mode. Shared sources,
# generated desktop C and ordinary objects remain usable without Vita flags.
private="$out/arm-p${PROFILE:-0}-d${BBV_DIRECT:-1}-r${BBV_REUSE:-0}-s${BBV_SCENE:-1}-c${BBV_COLLISION:-1}"
mkdir -p "$private"
private_jobs=()
private_fresh() {
    local obj=$1 dep
    shift
    [[ -s $obj && ${REBUILD:-0} != 1 ]] || return 1
    for dep; do
        [[ -f $dep && ! $dep -nt $obj ]] || return 1
    done
}
queue_private() {
    local src=$1 tool=$2 opt=$3 stem obj
    stem=$(basename "$src" .c)
    obj="$private/$stem.o"
    objects+=("$obj")
    local header=$tool extra=()
    if [[ $tool == math24 ]]; then extra+=(vita/wave16.py); fi
    if [[ $tool == probe_calls ]]; then header=profile; fi
    if [[ $tool == locale_table ]]; then header=ru; fi
    if private_fresh "$obj" "$src" "$game"/{recomp,functions}.h vita/build.sh "vita/$tool.py" "vita/$header.h" "${extra[@]}"; then
        return
    fi
    private_jobs+=("$src" "$tool" "$opt")
}
compile_image() {
    local src=$1 dir=$2 entry=$3 file obj
    local -a pending=()
    mkdir -p "$dir"
    for file in "$src"/code*.c "$src/$entry.c"; do
        if [[ $src == "$game" ]]; then
            case "${file##*/}" in
                code003.c) if [[ ${BBV_MATH:-1} == 1 ]]; then
                    queue_private "$file" wave16 -O2; continue
                fi ;;
                code027.c) if [[ ${BBV_TRI:-1} == 1 && ${BBV_REUSE:-0} != 1 ]]; then
                    queue_private "$file" wave16 -O2; continue
                fi ;;
                code007.c|code018.c|code019.c|code020.c|code026.c)
                    if [[ ${BBV_MATH24:-1} == 1 ]]; then
                        queue_private "$file" math24 -O3; continue
                    fi ;;
                code004.c) queue_private "$file" fade -O2; continue ;;
                code008.c) queue_private "$file" menu_span -O2; continue ;;
                code017.c|code022.c) queue_private "$file" scene_scan -O2; continue ;;
                code012.c) queue_private "$file" locale_table -O3; continue ;;
                code005.c) if [[ ${PROFILE:-0} == 1 || ${BBV_DIRECT:-1} == 1 ]]; then
                    queue_private "$file" probe_calls -O3; continue
                fi ;;
            esac
            if [[ ${BBV_REUSE:-0} == 1 ]] && grep -qF 'CALL(f_000D30FC);' "$file"; then
                queue_private "$file" vertex_reuse -O3
                continue
            fi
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
compile_image "$nr" build/recomp/vita-obj-nr entries-nr
compile_image "$game" build/recomp/vita-obj entries
echo "Vita private units: $((${#private_jobs[@]} / 3)) to compile"
if (( ${#private_jobs[@]} )); then
    printf '%s\0' "${private_jobs[@]}" | xargs -0 -P "$JOBS" -n3 bash -ec '
        dir=$1
        src=${@: -3:1}
        tool=${@: -2:1}
        stem="$dir/$(basename "$src" .c)"
        python3 "vita/$tool.py" "$src" "$stem.c"
        arm-vita-eabi-gcc "${!#}" -w "${@:2:$#-4}" -I"$(dirname "$src")" -Ivita -c "$stem.c" -o "$stem.o.tmp"
        mv "$stem.o.tmp" "$stem.o"
    ' bash "$private" "${flags[@]}" "${direct_flags[@]}" "${profile_flags[@]}"
fi
if [[ ${BBV_AFFINITY_TEST:-0} == 1 ]]; then
    profile_flags+=(-DBBV_AFFINITY_TEST)
fi
if [[ ${BBV_DRAW_RUN:-1} != 1 ]]; then direct_flags+=(-DBBV_NO_DRAW_RUN); fi
if [[ ${BBV_GEOMETRY_JOBS:-1} == 1 ]]; then direct_flags+=(-DBBV_GEOMETRY_JOBS); fi
if [[ ${BBV_MESH:-1} == 1 ]]; then direct_flags+=(-DBBV_MESH); fi
if [[ ${BBV_DOT:-1} == 1 ]]; then direct_ids+=(000D1A7C 000D1AC8); direct_flags+=(-DBBV_DOT); fi
if [[ ${BBV_GPU_BIAS:-1} == 1 ]]; then direct_flags+=(-DBBV_GPU_BIAS); fi
if [[ ${BBV_COLLISION_JOBS:-0} == 1 && ${BBV_MESH:-1} == 1 && ${BBV_COLLISION:-1} == 1 ]]; then
    direct_flags+=(-DBBV_COLLISION_JOBS)
fi
for src in vita/{platform,audio,ngage,ru,fast_math,collision}.c "$out/runtime/harness.c" "${profile_src[@]}"; do
    obj="$out/$(basename "${src%.c}").o"
    arm-vita-eabi-gcc -O2 -DNGA_RU "${direct_flags[@]}" "${profile_flags[@]}" "${flags[@]}" -Ivita -Ivita/include -Itools/armlift -I"$FLUXGL/source" \
        -I"$out" -I"$game" -c "$src" -o "$obj"
    objects+=("$obj")
done
# Only accelerate direct calls. Resumes still use the generated functions.
if [[ ${TOUCH:-1} == 1 ]]; then
    python3 vita/touch_pack.py "$out/touch.bin" --header "$out/touch_index.h"
    arm-vita-eabi-gcc -O2 "${flags[@]}" -Ivita -I"$out" -c vita/touch.c -o "$out/touch.o"
    objects+=("$out/touch.o")
fi
wrap=()
if [[ ${TOUCH:-1} == 1 ]]; then wrap+=(-Wl,--wrap=ng_read,--wrap=ng_raw_size); fi
for fn in "${direct_ids[@]}" 000D2D28 000D2D84 000781AC 0007795C 000BE154 000D30FC 000CC4DC 000CC4F4 000CC4EC 000CC4FC 000CC50C; do
    wrap+=("-Wl,--wrap=f_$fn")
done
arm-vita-eabi-gcc "${wrap[@]}" -Wl,-q,-T,vita/segments.ld "${flags[@]}" "${objects[@]}" \
    -Wl,--start-group "$FLUXGL/libvitaGL.a" -lz -lstdc++ -lc -lm -lmathneon -lvitashark \
    -lSceShaccCgExt -ltaihen_stub -lSceShaccCg_stub -lSceKernelDmacMgr_stub \
    -lSceGxm_stub -lScePower_stub -lSceCommonDialog_stub -lSceAppMgr_stub -lSceDisplay_stub \
    -lSceCtrl_stub -lSceTouch_stub -lSceAudio_stub -Wl,--end-group -o "$out/bounce.elf"
arm-vita-eabi-size "$out/bounce.elf"
arm-vita-eabi-strip --strip-debug "$out/bounce.elf"
vita-elf-create "$out/bounce.elf" "$out/bounce.velf"
vita-make-fself -c "$out/bounce.velf" "$out/eboot.bin"
vita-mksfoex -s TITLE_ID=LKBB00001 -s APP_VER=00.24 "Bounce Boing Touch Voyage" "$out/param.sfo"
vpk="$out/Bounce-Boing-Touch-Voyage-Vita-0.24.vpk"
if [[ ${PROFILE:-0} == 1 ]]; then vpk="$out/Bounce-Boing-Touch-Voyage-Vita-0.24-Profile.vpk"; fi
if [[ ${BBV_AFFINITY_TEST:-0} == 1 ]]; then vpk="${vpk%-Profile.vpk}-Affinity.vpk"; fi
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
    echo "Incomplete Vita artwork in $art_dir (see vita/README.md)" >&2
    exit 1
else
    echo "Missing LiveArea artwork in $art_dir" >&2; exit 1
fi
if [[ ${TOUCH:-1} == 1 && ${TOUCH_EXTERNAL:-0} != 1 ]]; then
    art+=(-a "$out/touch.bin=runtime/touch.bin")
    with_touch=1
else
    with_touch=0
fi
art+=(-a "vita/ru/DejaVu-LICENSE.txt=licenses/DejaVu-LICENSE.txt")
art+=(-a "vita/ui/OFL.txt=licenses/BBV-UI-OFL.txt")
for file in COPYING COPYING.LESSER CREDITS.md VITARENDER-UNLICENSE.txt; do
    art+=(-a "$FLUXGL/$file=licenses/FluxGL/$file")
done
vita-pack-vpk "${art[@]}" -s "$out/param.sfo" -b "$out/eboot.bin" \
    -a "$game/image.txt=runtime/game/image.txt" \
    -a "$game/imports.tsv=runtime/game/imports.tsv" \
    -a "$nr/imports.tsv=runtime/nrenderer/imports.tsv" "$vpk"
python3 - "$vpk" "$with_art" "$with_touch" <<'PY'
import struct, sys, zipfile
from xml.etree import ElementTree as ET
with zipfile.ZipFile(sys.argv[1]) as z:
    expected = {"eboot.bin", "sce_sys/param.sfo", "runtime/game/image.txt",
                "runtime/game/imports.tsv", "runtime/nrenderer/imports.tsv"}
    if sys.argv[3]=="1": expected.add("runtime/touch.bin")
    area = "sce_sys/livearea/contents/"
    images = {"sce_sys/icon0.png": (128,128), "sce_sys/pic0.png": (960,544),
              area+"bg0.png": (840,500), area+"startup.png": (280,158)}
    expected.add("licenses/DejaVu-LICENSE.txt")
    expected.add("licenses/BBV-UI-OFL.txt")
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
    if b"00.24" not in z.read("sce_sys/param.sfo"):
        raise SystemExit("Unexpected version")
    if z.testzip() or {p.filename for p in z.infolist() if not p.is_dir()} != expected:
        raise SystemExit("Unexpected VPK contents")
    if b"LKBB00001" not in z.read("sce_sys/param.sfo") or z.read("eboot.bin")[:4] != b"SCE\0":
        raise SystemExit("Invalid SFO or SELF")
print("Verified", sys.argv[1])
PY
