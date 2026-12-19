#!/usr/bin/env bash
# Build the standalone Gallium tests (no Dolphin needed).
# Usage: scripts/build_tests.sh MESA_BUILD_DIR [OUT_DIR]
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
bld="${1:?mesa build dir}"; out="${2:-$here/build-tests}"
lib="$bld/src/gallium/targets/emugallium"
mkdir -p "$out"
for s in vert frag; do
  glslangValidator -V --target-env vulkan1.1 -o "$out/triangle.$s.spv" "$here/tests/triangle/triangle.$s"
done
${CC:-cc} -O2 -Wall -Wextra -I"$here/include" "$here/tests/triangle/triangle.c" \
  -L"$lib" -lemugallium -Wl,-rpath,"$lib" -o "$out/triangle"
for s in fullscreen.vert sample.frag; do
  glslangValidator -V --target-env vulkan1.1 -o "$out/$s.spv" "$here/tests/roundtrip/$s"
done
${CC:-cc} -O2 -Wall -Wextra -I"$here/include" "$here/tests/roundtrip/roundtrip.c" \
  -L"$lib" -lemugallium -Wl,-rpath,"$lib" -o "$out/roundtrip"
echo "built $out/triangle $out/roundtrip"
