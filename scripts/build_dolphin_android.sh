#!/usr/bin/env bash
# Build Dolphin for Android (arm64-v8a) with the Gallium backend, packaging
# libemugallium_dolphin.so from scripts/build_emugallium_android.sh into the APK.
# Dolphin loads the library at run time (EmugLoader), so the APK also runs without it.
#
# Usage: scripts/build_dolphin_android.sh DOLPHIN_SRC LIBEMUGALLIUM_DOLPHIN_SO [debug|release]
#   needs the Android SDK (ANDROID_HOME / local.properties) and the NDK that
#   Dolphin's Gradle config asks for; the first build downloads Gradle dependencies.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
src="${1:?dolphin source dir}"; lib="${2:?libemugallium_dolphin.so}"; kind="${3:-debug}"
"$here/scripts/apply_dolphin_overlay.sh" "$src"
jni="$src/Source/Android/app/src/main/jniLibs/arm64-v8a"
mkdir -p "$jni"
cp "$lib" "$jni/libemugallium_dolphin.so"
logdir="$here/validation/logs"; mkdir -p "$logdir"; stamp="$(date +%Y%m%d-%H%M%S)"
task="assembleDebug"; [ "$kind" = release ] && task="assembleRelease"
start=$(date +%s)
( cd "$src/Source/Android" && ./gradlew "$task" -Pemugallium.include="$here/include" ) \
  2>&1 | tee "$logdir/android-dolphin-$stamp.log" | tail -5
end=$(date +%s)
echo "build_seconds=$((end-start))"
find "$src/Source/Android/app/build/outputs/apk" -name '*.apk' -newer "$lib" -print
