#!/usr/bin/env bash
# Bootstrap the vendored analysis engines used by this project.
#
# Ghidra is the decompiler backend. It is not committed to the tree; this
# script fetches the pinned release and verifies it. Re-run it after a
# machine wipe.
set -euo pipefail

GHIDRA_VERSION="12.1.4"
GHIDRA_BUILD="20260921"
GHIDRA_ZIP="ghidra_${GHIDRA_VERSION}_PUBLIC_${GHIDRA_BUILD}.zip"
GHIDRA_URL="https://github.com/NationalSecurityAgency/ghidra/releases/download/Ghidra_${GHIDRA_VERSION}_build/${GHIDRA_ZIP}"

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VENDOR="$ROOT/vendor"
DEST="$VENDOR/ghidra_${GHIDRA_VERSION}_PUBLIC"

if [ -x "$DEST/ghidraRun" ]; then
    echo "Ghidra already present: $DEST"
    exit 0
fi

mkdir -p "$VENDOR"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

echo "Downloading $GHIDRA_ZIP ..."
curl -fSL -o "$TMP/$GHIDRA_ZIP" "$GHIDRA_URL"

echo "Verifying archive ..."
unzip -tq "$TMP/$GHIDRA_ZIP"

echo "Extracting ..."
unzip -q -o "$TMP/$GHIDRA_ZIP" -d "$VENDOR"

echo "Ghidra installed at $DEST"
