#!/usr/bin/env bash
# Cross-build libemugallium_dolphin.so for Android (aarch64) with the NDK:
# freedreno over KGSL (Adreno) + softpipe as the fallback. No LLVM, no GL/EGL.
# See docs/ARCHITECTURE.md §7.4.
#
# Usage: scripts/build_emugallium_android.sh MESA_SRC BUILD_DIR
#   env ANDROID_NDK_HOME (required), ANDROID_API (default 29),
#       GALLIUM_DRIVERS (default freedreno,softpipe; add panfrost later),
#       EXTRA_MESON_ARGS (more meson options; a change reconfigures the build folder)
# libdrm is not in the NDK: meson builds it from Mesa's subprojects/libdrm.wrap
# (needs network the first time).
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
src="${1:?mesa source}"; bld="${2:?build dir}"
ndk="${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME to the NDK (r27 or newer; r30 tested elsewhere)}"
api="${ANDROID_API:-29}"
drivers="${GALLIUM_DRIVERS:-freedreno,softpipe}"
tc="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
[ -x "$tc/aarch64-linux-android${api}-clang" ] || { echo "no clang for API $api in $tc" >&2; exit 1; }

"$here/scripts/apply_overlay.sh" "$src"
mkdir -p "$bld"
# next to the build folder, not inside it: meson setup --wipe empties the folder
cross="${bld%/}.android-aarch64.cross"
cat > "$cross" <<CROSS
[binaries]
c = '$tc/aarch64-linux-android${api}-clang'
cpp = '$tc/aarch64-linux-android${api}-clang++'
ar = '$tc/llvm-ar'
strip = '$tc/llvm-strip'
pkg-config = '/bin/false'

[built-in options]
# liblog/libsync are public NDK libraries (mesa-patches/0002 uses them instead of AOSP's)
c_link_args = ['-llog', '-lsync']
cpp_link_args = ['-llog', '-lsync']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
CROSS

logdir="$here/validation/logs"; mkdir -p "$logdir"
stamp="$(date +%Y%m%d-%H%M%S)"
# libdrm: Mesa only takes the wrap when allow-fallback-for lists it (its dependency() call passes
# allow_fallback explicitly, which --force-fallback-for alone does not override). Linked
# statically so the APK needs no libdrm.so; intel is off (it wants libpciaccess).
args=(--cross-file "$cross"
  --force-fallback-for=libdrm -Dallow-fallback-for=libdrm
  -Dlibdrm:default_library=static -Dlibdrm:intel=disabled
  -Dbuildtype=release -Db_ndebug=true
  -Dplatforms= -Dplatform-sdk-version="$api"
  -Dgallium-drivers="$drivers" -Dvulkan-drivers= -Dfreedreno-kmds=kgsl
  -Dllvm=disabled -Dopengl=false -Dglx=disabled -Degl=disabled -Dgbm=disabled
  -Dgles1=disabled -Dgles2=disabled
  -Dxmlconfig=disabled -Dexpat=disabled -Dzstd=disabled -Dperfetto=false
  -Dandroid-libbacktrace=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled
  -Dgallium-va=disabled -Dgallium-rusticl=false -Dteflon=false
  -Dvideo-codecs=
  -Demugallium=true -Demugallium-name=emugallium_dolphin
  ${EXTRA_MESON_ARGS:-})
# reconfigure from scratch when the options changed since the last run
sig="$(printf '%s\n' "${args[@]}" | sha256sum | cut -c1-16)"
if [ ! -f "$bld/build.ninja" ] || [ "$(cat "$bld/.emug-args" 2>/dev/null)" != "$sig" ]; then
  if [ -f "$bld/build.ninja" ]; then set -- --wipe; else set --; fi
  meson setup "$@" "$bld" "$src" "${args[@]}" 2>&1 | tee "$logdir/android-meson-setup-$stamp.log"
  # libdrm must come from Mesa's wrap (built inside the build folder); the
  # meson log wording varies, so look at the generated build instead
  if ! grep -q "subprojects/libdrm" "$bld/build.ninja"; then
    echo "error: libdrm was not built from Mesa's wrap (see the meson log above;" \
         "the first run downloads libdrm from dri.freedesktop.org)" >&2
    exit 1
  fi
  echo "$sig" > "$bld/.emug-args"
fi
ninja -C "$bld" src/gallium/targets/emugallium/libemugallium_dolphin.so 2>&1 | tee "$logdir/android-build-$stamp.log"
lib="$bld/src/gallium/targets/emugallium/libemugallium_dolphin.so"
"$tc/llvm-readelf" -d "$lib" | grep -E 'SONAME|NEEDED' || true
echo "library: $lib"
