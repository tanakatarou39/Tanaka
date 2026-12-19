#!/usr/bin/env bash
# Fetch Dolphin at the pinned commit (once), add the Gallium backend and build the NoGUI binary.
# Usage: scripts/build_dolphin.sh DOLPHIN_SRC DOLPHIN_BUILD MESA_BUILD_DIR
#   MESA_BUILD_DIR is where build_emugallium.sh built libemugallium.so.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
. "$here/scripts/mesa_pin.env"
src="${1:?dolphin source dir}"; bld="${2:?dolphin build dir}"; mesa_bld="${3:?mesa build dir}"
lib="$mesa_bld/src/gallium/targets/emugallium/libemugallium.so"
[ -f "$lib" ] || { echo "missing $lib (run build_emugallium.sh first)" >&2; exit 1; }
if [ ! -d "$src/.git" ]; then
  git clone "$DOLPHIN_GIT_URL" "$src"
  touch "$src/.git/dolphin-gallium-managed"
fi
# This script resets the tree to the pin (the overlay edits are re-applied below), so it
# only works on a clone it made itself, never on a Dolphin checkout with other work in it.
if [ ! -f "$src/.git/dolphin-gallium-managed" ]; then
  echo "error: $src was not cloned by this script; give an empty path for a separate clone" >&2
  exit 1
fi
git -C "$src" cat-file -e "$DOLPHIN_COMMIT^{commit}" 2>/dev/null ||
  git -C "$src" fetch -q origin "$DOLPHIN_COMMIT" 2>/dev/null || git -C "$src" fetch -q origin
git -C "$src" checkout -q -f "$DOLPHIN_COMMIT"
git -C "$src" submodule update --init --recursive --depth 1 \
  $(git -C "$src" config --file .gitmodules --get-regexp path | awk '{print $2}' \
    | grep -v -e Qt -e FFmpeg-bin -e wil -e libadrenotools) 
"$here/scripts/apply_dolphin_overlay.sh" "$src"
logdir="$here/validation/logs"; mkdir -p "$logdir"; stamp="$(date +%Y%m%d-%H%M%S)"
if [ ! -f "$bld/build.ninja" ]; then
  cmake -S "$src" -B "$bld" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_NOGUI=ON -DENABLE_QT=OFF -DENABLE_TESTS=OFF -DENABLE_ANALYTICS=OFF \
    -DUSE_DISCORD_PRESENCE=OFF -DENABLE_AUTOUPDATE=OFF -DUSE_RETRO_ACHIEVEMENTS=OFF \
    -DENABLE_LLVM=OFF -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
    -DENABLE_GALLIUM=ON -DEMUGALLIUM_INCLUDE_DIR="$here/include" -DEMUGALLIUM_LIBRARY="$lib" \
    ${EXTRA_CMAKE_ARGS:-} \
    2>&1 | tee "$logdir/dolphin-cmake-$stamp.log"
fi
start=$(date +%s)
ninja -C "$bld" dolphin-emu-nogui 2>&1 | tee "$logdir/dolphin-build-$stamp.log" | tail -3
echo "build_seconds=$(( $(date +%s) - start ))" | tee -a "$logdir/dolphin-build-$stamp.log"
echo "binary: $bld/Binaries/dolphin-emu-nogui"
