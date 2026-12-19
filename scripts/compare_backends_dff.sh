#!/usr/bin/env bash
# Render one FIFO log (.dff) with two Dolphin video backends and compare a dumped frame.
# Usage: scripts/compare_backends_dff.sh DOLPHIN_BIN FILE.dff [SECONDS] [REF_BACKEND] [TEST_BACKEND]
#   defaults: 8 seconds, Vulkan as the reference, Gallium as the test
#   env: EMUG_DRIVER for the Gallium backend (llvmpipe / softpipe / hw / unset = auto)
#        FRAME (default 10): which dumped frame to compare (frame numbers start at 1)
# Output: validation/results/<commit>/<host>/dff_<name>_f<frame>[_threaded][_<BENCH_LABEL>]/
#         {<backend>.png,<backend>.log,compare.json}   (one folder per condition)
set -uo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
bin="${1:?dolphin-emu-nogui}"; dff="${2:?file.dff}"; secs="${3:-8}"
ref="${4:-Vulkan}"; test="${5:-Gallium}"; frame="${FRAME:-10}"
commit="$(git -C "$here" rev-parse --short HEAD 2>/dev/null || echo nocommit)"
name="$(basename "$dff" .dff)"
frame_for_dir="${FRAME:-10}"
cond="_f${frame_for_dir}"
[ "${EMUG_THREADED:-0}" != "0" ] && cond="${cond}_threaded"
[ -n "${BENCH_LABEL:-}" ] && cond="${cond}_${BENCH_LABEL}"
out="$here/validation/results/$commit/${RESULT_HOST:-local}/dff_${name}${cond}"; mkdir -p "$out"
"$here/scripts/collect_env.sh" > "$out/env.txt"
for b in "$ref" "$test"; do
  user="$(mktemp -d)"; mkdir -p "$user/Config"
  printf '[Movie]\nDumpFrames = True\nDumpFramesSilent = True\n' > "$user/Config/Dolphin.ini"
  printf '[Settings]\nDumpFramesAsImages = True\n' > "$user/Config/GFX.ini"
  USER_DIR="$user" "$here/scripts/run_dolphin.sh" "$bin" "$dff" "$secs" "$b" > "$out/$b.log" 2>&1
  echo "$b: exit=$? frames=$(ls "$user/Dump/Frames" 2>/dev/null | wc -l)" | tee -a "$out/summary.txt"
  cp "$user/Dump/Frames/framedump_$frame.png" "$out/$b.png" 2>/dev/null || echo "$b: no frame $frame" | tee -a "$out/summary.txt"
  rm -rf "$user"
done
python3 "$here/scripts/compare_images.py" "$out/$ref.png" "$out/$test.png" \
  | tee "$out/compare.json"
