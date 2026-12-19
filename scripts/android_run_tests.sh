#!/usr/bin/env bash
# Push the Android test folder to a phone over adb and run the triangle and roundtrip
# tests on the GPU through KGSL (and on softpipe for comparison).
# Usage: scripts/android_run_tests.sh OUT_DIR   (from build_tests_android.sh)
#   env ADB (default adb), ANDROID_SERIAL to pick a device, FD_DEBUG (e.g. sysmem),
#       (FD_DEBUG=msgs prints freedreno's own messages; Mesa errors go to stderr via MESA_LOG=file)
#       KEEP=1 to keep /data/local/tmp/emug on the phone (removed by default)
set -euo pipefail
out="${1:?test folder}"; adb="${ADB:-adb}"
dst=/data/local/tmp/emug
"$adb" shell "rm -rf $dst && mkdir -p $dst"
"$adb" push "$out/." "$dst/" >/dev/null
"$adb" shell "ls -l /dev/kgsl-3d0 /dev/mali0 2>&1; getprop ro.product.model; getprop ro.build.version.release; getprop ro.hardware" || true
for drv in kgsl softpipe; do
  echo "== roundtrip $drv"
  "$adb" shell "cd $dst && MESA_LOG=file FD_MESA_DEBUG=${FD_DEBUG:-} LD_LIBRARY_PATH=$dst ./roundtrip --driver $drv --shaders $dst" || true
  echo "== triangle $drv"
  "$adb" shell "cd $dst && MESA_LOG=file FD_MESA_DEBUG=${FD_DEBUG:-} LD_LIBRARY_PATH=$dst ./triangle --driver $drv --shaders $dst --out $dst/tri_$drv.ppm" || true
done
"$adb" pull "$dst/tri_kgsl.ppm" "$out/" >/dev/null 2>&1 || true
"$adb" pull "$dst/tri_softpipe.ppm" "$out/" >/dev/null 2>&1 || true
echo "images (if any) pulled to $out"
# leave nothing behind on the phone unless KEEP=1
[ "${KEEP:-0}" = 1 ] || "$adb" shell "rm -rf $dst"
