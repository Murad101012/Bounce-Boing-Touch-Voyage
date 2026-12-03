#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDL3_DIR="$ROOT/build/android-sdl3"
ASSETS_DST="$ROOT/android/app/src/main/assets/game_data"

export ANDROID_HOME="${ANDROID_HOME:-/opt/android-sdk}"
export ANDROID_SDK_ROOT="$ANDROID_HOME"
if [ -d "/usr/lib/jvm/java-21-openjdk" ]; then
    export JAVA_HOME="/usr/lib/jvm/java-21-openjdk"
    export PATH="$JAVA_HOME/bin:$PATH"
fi

# 1. Fetch SDL3 release-3.4.20 if missing
if [ ! -f "$SDL3_DIR/CMakeLists.txt" ]; then
    echo "==> Cloning SDL3 release-3.4.20 into $SDL3_DIR..."
    git clone --depth 1 --branch release-3.4.20 https://github.com/libsdl-org/SDL.git "$SDL3_DIR"
fi

# 2. Stage play-only runtime assets into APK assets/game_data/
echo "==> Staging runtime assets into $ASSETS_DST..."
rm -rf "$ASSETS_DST"
mkdir -p "$ASSETS_DST/build/recomp/game" "$ASSETS_DST/build/recomp/nrenderer"
cp -a "$ROOT/build/sis-game" "$ASSETS_DST/build/"
rm -f "$ASSETS_DST/build/sis-game"/*.exe "$ASSETS_DST/build/sis-game"/*.dll
cp -a "$ROOT/build/nrenderer-rebased.dll" "$ASSETS_DST/build/"
for f in image.txt text.bin data.bin imports.tsv; do
    cp -a "$ROOT/build/recomp/game/$f" "$ASSETS_DST/build/recomp/game/"
done
cp -a "$ROOT/build/recomp/nrenderer/imports.tsv" "$ASSETS_DST/build/recomp/nrenderer/"
if [ -d "$ROOT/android/ctrl_icons" ]; then
    cp -a "$ROOT/android/ctrl_icons" "$ASSETS_DST/"
fi

# 3. Configure local.properties and Gradle wrapper (8.11.1 for AGP 8.7.3 + Java 21)
printf 'sdk.dir=%s\n' "$ANDROID_HOME" > "$ROOT/android/local.properties"
cd "$ROOT/android"
if [ ! -x "./gradlew" ]; then
    echo "==> Generating Gradle 8.11.1 wrapper..."
    gradle wrapper --gradle-version 8.11.1
fi

# 4. Build Debug APK (remove stale APK to avoid incremental zip bloat)
echo "==> Building Android APK (arm64-v8a, minSdk 24, targetSdk 34)..."
rm -f "$ROOT/android/app/build/outputs/apk/debug/app-debug.apk"
./gradlew assembleDebug

APK_SRC="$ROOT/android/app/build/outputs/apk/debug/app-debug.apk"
APK_DST="$ROOT/build/BounceBoingVoyage-android.apk"
cp -f "$APK_SRC" "$APK_DST"
echo "==> SUCCESS! APK built at: $APK_DST"
ls -lh "$APK_DST"
