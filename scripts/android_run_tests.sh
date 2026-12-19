#!/usr/bin/env bash
# Push the Android test folder to a phone over adb and run the triangle and roundtrip
# tests on the GPU through KGSL (and on softpipe for comparison).
# Usage: scripts/android_run_tests.sh OUT_DIR   (from build_tests_android.sh)
#   env ADB (default adb), ANDROID_SERIAL to pick a device, FD_DEBUG (e.g. sysmem),
#       (FD_DEBUG=msgs prints freedreno's own messages; Mesa errors go to stderr via MESA_LOG=file)
#       DEVICE_ENV="A=1 B=2" extra environment for the tests on the phone (e.g. EMUG_BUILTIN_SHADERS=1),
#       DRIVERS (default "kgsl softpipe"), TESTS=triangle to skip roundtrip,
#       KEEP=1 to keep /data/local/tmp/emug on the phone (removed by default)
set -euo pipefail
out="${1:?test folder}"; adb="${ADB:-adb}"
dst=/data/local/tmp/emug
"$adb" shell "rm -rf $dst && mkdir -p $dst"
"$adb" push "$out/." "$dst/" >/dev/null
"$adb" shell "ls -l /dev/kgsl-3d0 /dev/mali0 2>&1; getprop ro.product.model; getprop ro.build.version.release; getprop ro.hardware; cat /sys/class/kgsl/kgsl-3d0/gpu_model 2>/dev/null" || true
# device time, to read only the crash reports written by these runs
since="$("$adb" shell "date '+%m-%d %H:%M:%S.000'" | tr -d '\r')"
for drv in ${DRIVERS:-kgsl softpipe}; do
  if [ "${TESTS:-roundtrip triangle}" != triangle ]; then
    echo "== roundtrip $drv"
    "$adb" shell "cd $dst && MESA_LOG=file FD_MESA_DEBUG=${FD_DEBUG:-} ${DEVICE_ENV:-} LD_LIBRARY_PATH=$dst ./roundtrip --driver $drv --shaders $dst" || true
  fi
  echo "== triangle $drv"
  "$adb" shell "cd $dst && MESA_LOG=file FD_MESA_DEBUG=${FD_DEBUG:-} ${DEVICE_ENV:-} LD_LIBRARY_PATH=$dst ./triangle --driver $drv --shaders $dst --out $dst/tri_$drv.ppm" || true
done
# a crash (e.g. SIGSEGV) leaves a backtrace in the crash log; show only our programs' entries
echo "== crash reports since $since (empty if none)"
"$adb" shell "logcat -d -b main -b crash -T '$since' -s DEBUG" 2>/dev/null | awk '/Cmdline: .*(roundtrip|triangle)/{p=1} /^-+ beginning of|\*\*\* \*\*\* \*\*\*/{if(p)print "";p=0} p' | grep -E "Cmdline|signal|Abort|fault addr|#[0-9]+ pc|backtrace" | head -120 || true
"$adb" pull "$dst/tri_kgsl.ppm" "$out/" >/dev/null 2>&1 || true
"$adb" pull "$dst/tri_softpipe.ppm" "$out/" >/dev/null 2>&1 || true
echo "images (if any) pulled to $out"
# leave nothing behind on the phone unless KEEP=1
[ "${KEEP:-0}" = 1 ] || "$adb" shell "rm -rf $dst"
