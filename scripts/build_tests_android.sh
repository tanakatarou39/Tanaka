#!/usr/bin/env bash
# Build tests/triangle and tests/roundtrip for Android (aarch64) against an Android build of
# libemugallium_dolphin.so, plus the SPIR-V they load (compiled on the host).
# Usage: scripts/build_tests_android.sh ANDROID_MESA_BUILD_DIR OUT_DIR
#   env ANDROID_NDK_HOME (required), ANDROID_API (default 29)
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
bld="${1:?android mesa build dir}"; out="${2:?out dir}"
ndk="${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME}"; api="${ANDROID_API:-29}"
cc="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android${api}-clang"
libdir="$bld/src/gallium/targets/emugallium"
mkdir -p "$out"
for t in triangle roundtrip; do
  "$cc" -O2 -I"$here/include" "$here/tests/$t/$t.c" -L"$libdir" -lemugallium_dolphin -lm \
    -Wl,-rpath,'$ORIGIN' -o "$out/$t"
done
for f in "$here"/tests/triangle/*.vert "$here"/tests/triangle/*.frag \
         "$here"/tests/roundtrip/*.vert "$here"/tests/roundtrip/*.frag; do
  [ -e "$f" ] || continue
  glslangValidator -V --target-env vulkan1.0 -o "$out/$(basename "$f").spv" "$f" >/dev/null
done
cp "$libdir/libemugallium_dolphin.so" "$out/"
echo "built $out (push the whole folder to the phone)"
