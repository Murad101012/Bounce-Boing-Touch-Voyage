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
for cmd in arm-vita-eabi-gcc arm-vita-eabi-strip vita-elf-create vita-make-fself vita-mksfoex vita-pack-vpk python3; do
    command -v "$cmd" >/dev/null || { echo "Missing tool: $cmd" >&2; exit 1; }
done
for path in game.n-gage build/ngage-parts/part3_Game.sis build/nrenderer-rebased.dll \
    "$game"/{code000.c,entries.c,recomp.h,functions.h,image.txt,text.bin,data.bin,imports.tsv} \
    "$nr"/{code000.c,entries-nr.c,recomp.h,functions.h,imports.tsv} \
    "$FLUXGL"/{libvitaGL.a,source/vitaGL.h}; do
    [[ -s "$path" ]] || { echo "Missing input: $path (see docs/vita.md)" >&2; exit 1; }
done
python3 tools/armlift/vita_index.py "$out/ngage_index.h"
flags=(-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -ffp-contract=off -fno-math-errno -fno-strict-aliasing)
objects=()
compile_image() {
    local src=$1 dir=$2 entry=$3 file obj
    local -a pending=()
    mkdir -p "$dir"
    for file in "$src"/code*.c "$src/$entry.c"; do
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
            arm-vita-eabi-gcc -O1 -w "${@:2:$#-2}" -I"$(dirname "$file")" -c "$file" -o "$obj.tmp"
            mv "$obj.tmp" "$obj"
        ' bash "$dir" "${flags[@]}"
    fi
}
compile_image "$nr" build/recomp/vita-obj-nr entries-nr
compile_image "$game" build/recomp/vita-obj entries
for src in vita/{platform,audio,ngage}.c tools/armlift/harness.c; do
    obj="$out/$(basename "${src%.c}").o"
    arm-vita-eabi-gcc -O2 "${flags[@]}" -Ivita -Ivita/include -I"$FLUXGL/source" \
        -I"$out" -I"$game" -c "$src" -o "$obj"
    objects+=("$obj")
done
arm-vita-eabi-gcc -Wl,-q "${flags[@]}" "${objects[@]}" \
    -Wl,--start-group "$FLUXGL/libvitaGL.a" -lz -lstdc++ -lc -lm -lmathneon -lvitashark \
    -lSceShaccCgExt -ltaihen_stub -lSceShaccCg_stub -lSceKernelDmacMgr_stub \
    -lSceGxm_stub -lSceCommonDialog_stub -lSceAppMgr_stub -lSceDisplay_stub \
    -lSceCtrl_stub -lSceTouch_stub -lSceAudio_stub -Wl,--end-group -o "$out/bounce.elf"
arm-vita-eabi-size "$out/bounce.elf"
arm-vita-eabi-strip --strip-debug "$out/bounce.elf"
vita-elf-create "$out/bounce.elf" "$out/bounce.velf"
vita-make-fself -c "$out/bounce.velf" "$out/eboot.bin"
vita-mksfoex -s TITLE_ID=LKBB00001 -s APP_VER=00.01 "Bounce Boing Voyage" "$out/param.sfo"
vpk="$out/Bounce-Boing-Touch-Voyage-Vita.vpk"
vita-pack-vpk -s "$out/param.sfo" -b "$out/eboot.bin" \
    -a "$game/image.txt=runtime/game/image.txt" \
    -a "$game/imports.tsv=runtime/game/imports.tsv" \
    -a "$nr/imports.tsv=runtime/nrenderer/imports.tsv" "$vpk"
python3 - "$vpk" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    expected = {"eboot.bin", "sce_sys/param.sfo", "runtime/game/image.txt",
                "runtime/game/imports.tsv", "runtime/nrenderer/imports.tsv"}
    if z.testzip() or {p.filename for p in z.infolist() if not p.is_dir()} != expected:
        raise SystemExit("Unexpected VPK contents")
    if b"LKBB00001" not in z.read("sce_sys/param.sfo") or z.read("eboot.bin")[:4] != b"SCE\0":
        raise SystemExit("Invalid SFO or SELF")
print("Verified", sys.argv[1])
PY
