#!/usr/bin/env bash
# Configure (once) and build libemugallium.so from a pinned Mesa tree.
# Re-running only rebuilds what changed (ninja + ccache).
#
# Usage: scripts/build_emugallium.sh MESA_SRC BUILD_DIR [GALLIUM_DRIVERS]
#   GALLIUM_DRIVERS default: llvmpipe,softpipe,radeonsi
#   (add iris for Intel, nouveau for NVIDIA, zink to compare against Vulkan)
#   env EXTRA_MESON_ARGS: more meson options for the first configure, e.g.
#   "-Dfreedreno-kmds=msm,kgsl" with freedreno (Adreno over KGSL, see docs/ARCHITECTURE.md §7)
#   env LLVM_CONFIG: llvm-config of the LLVM to use (see below)
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
src="${1:?mesa source}"; bld="${2:?build dir}"; drivers="${3:-llvmpipe,softpipe,radeonsi}"
"$here/scripts/apply_overlay.sh" "$src"
export CC="${CC:-ccache gcc}" CXX="${CXX:-ccache g++}"
logdir="$here/validation/logs"; mkdir -p "$logdir"
stamp="$(date +%Y%m%d-%H%M%S)"
# LLVM_CONFIG=/path/to/llvm-config picks the LLVM to build with. Mesa main wants the
# SPIRV-LLVM-Translator (for iris' mesa_clc) to match LLVM's major.minor, so point this at
# the LLVM that matches the installed translator when the default LLVM is newer.
native=()
if [ -n "${LLVM_CONFIG:-}" ]; then
  nf="${bld%/}.native-llvm.ini"
  printf "[binaries]\nllvm-config = '%s'\n" "$LLVM_CONFIG" > "$nf"
  native=(--native-file "$nf")
fi
if [ ! -f "$bld/build.ninja" ]; then
  meson setup "${native[@]}" "$bld" "$src" \
    -Dbuildtype=debugoptimized -Db_ndebug=true \
    -Dgallium-drivers="$drivers" -Dvulkan-drivers= -Dplatforms= \
    -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dgles1=disabled -Dgles2=disabled \
    -Dllvm=enabled -Dshared-llvm=enabled -Dvideo-codecs= \
    -Dgallium-va=disabled -Dgallium-rusticl=false -Dteflon=false \
    -Dlmsensors=disabled -Dvalgrind=disabled -Dlibunwind=disabled \
    -Demugallium=true ${EXTRA_MESON_ARGS:-} 2>&1 | tee "$logdir/meson-setup-$stamp.log"
fi
start=$(date +%s)
ninja -C "$bld" src/gallium/targets/emugallium/libemugallium.so 2>&1 | tee "$logdir/build-emugallium-$stamp.log"
end=$(date +%s)
steps=$(grep -cE '^\[[0-9]+/[0-9]+\]' "$logdir/build-emugallium-$stamp.log" || true)
echo "build_seconds=$((end-start)) ninja_steps=$steps drivers=$drivers" | tee -a "$logdir/build-emugallium-$stamp.log"
command -v ccache >/dev/null && ccache -s | head -6 | tee -a "$logdir/build-emugallium-$stamp.log"
echo "library: $bld/src/gallium/targets/emugallium/libemugallium.so"
