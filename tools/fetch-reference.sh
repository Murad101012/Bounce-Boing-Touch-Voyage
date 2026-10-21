#!/usr/bin/env bash
# Fetch public reference data that documents the N-Gage QD platform.
#
# These are EKA2L1's export tables for the N-Gage ROM (GPL-3.0, so they
# are fetched rather than vendored). The "_n" variants are the N-Gage
# builds: epoc6_n.def is N-Gage 1.0 (Symbian 6.1) and epoc9_n.def is
# N-Gage 2.0 / QD (Symbian 7.0+).
#
# They give the complete list of exported symbol names per ROM library,
# which is how the Symbian and N-Gage APIs get their names: Symbian
# exports by ordinal only, so the names live here, not in the ROM.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEST="$ROOT/build/reference"
BASE="https://raw.githubusercontent.com/EKA2L1/EKA2L1/master/src/emu/bridge/include/bridge"

mkdir -p "$DEST"
for f in epoc6_n.def epoc9_n.def epoc6.def epoc9.def; do
    echo "fetching $f ..."
    curl -fsSL -o "$DEST/$f" "$BASE/$f"
    printf '  %-14s %7s lines\n' "$f" "$(wc -l < "$DEST/$f")"
done

cat <<'EOF'

Reference data in build/reference/.

  epoc9_n.def  N-Gage 2.0 / QD ROM export names, 26 libraries
               (euser, avkon, fbscli, eventmedapi, libGLES_CM, ...)
  epoc6_n.def  N-Gage 1.0 / Symbian 6.1 export names
  epoc9.def    Symbian 9.x export names
  epoc6.def    Symbian 6.x export names

Format: LIB(<library>) followed by EXPORT("<mangled name>", <id>) lines.

EKA2L1 is GPL-3.0; these files are fetched at build time rather than
vendored so that this project's licensing stays clean.
EOF
