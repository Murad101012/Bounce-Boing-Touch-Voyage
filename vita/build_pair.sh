#!/usr/bin/env bash
# Both builds use the same title ID and saves. Keep packages from earlier
# versions and publish only after the release and profiler pass verification.
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH="${VITASDK:-/usr/local/vitasdk}/bin:$PATH"
out=${BBV_RELEASE_DIR:-build/vita/BBV-Vita}
mkdir -p tmp "$out"
work=$(mktemp -d tmp/bbv-pair.XXXXXX)
trap 'rm -rf "$work"' EXIT
for profile in 0 1; do
    PROFILE=$profile BBV_AFFINITY_TEST=0 bash vita/build.sh | tee "$work/build"
    vpk=$(sed -n 's/^Verified \(build\/vita\/.*\.vpk\)$/\1/p' "$work/build")
    [[ -s $vpk ]] || { echo "Missing verified package" >&2; exit 1; }
    arm-vita-eabi-nm build/vita/bounce.elf > "$work/symbols"
    if [[ $profile == 0 ]]; then
        if grep -q ' bbv_prof_' "$work/symbols"; then
            echo "Profiling code found in release" >&2; exit 1
        fi
        stem=$(basename "$vpk" .vpk)
        cp "$vpk" "$work/$stem-Release.vpk"
    else
        grep -q ' bbv_prof_frame$' "$work/symbols"
        [[ ${vpk##*/} == "$stem-Profile.vpk" ]]
        cp "$vpk" "$work/$stem-Profile.vpk"
    fi
done
python3 - "$work" <<'PY'
import sys
from pathlib import Path
from zipfile import ZipFile
release, profile = sorted(Path(sys.argv[1]).glob("*.vpk"), reverse=True)
with ZipFile(release) as a, ZipFile(profile) as b:
    if set(a.namelist()) != set(b.namelist()) or any(
            (a.read(k) != b.read(k)) != (k == "eboot.bin") for k in a.namelist()):
        raise SystemExit("Unexpected difference between Release and Profile")
PY
mv "$work"/*.vpk "$out/"
printf 'Ready %s\n' "$out/$stem-"{Release,Profile}.vpk
