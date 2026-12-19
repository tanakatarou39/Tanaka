#!/usr/bin/env bash
# CPU-cost benchmark of video backends on one FIFO log, with the speed limit off and no
# frame dumping. Each backend runs RUNS times; the perf-summary lines are collected.
# Usage: scripts/bench_dff.sh DOLPHIN_BIN FILE.dff [SECONDS] [BACKEND...]
#   default backends: Vulkan Gallium OGL;  env: RUNS (default 3), EMUG_DRIVER for Gallium
#   For OpenGL on zink set MESA_LOADER_DRIVER_OVERRIDE=zink yourself and label the run
#   with BENCH_LABEL (e.g. BENCH_LABEL=ogl-zink); the label goes into summary.txt and file names.
# Output: validation/results/<commit>/<host>/bench_<name>/{env.txt,<backend>_<n>.log,summary.txt}
set -uo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
bin="${1:?dolphin-emu-nogui}"; dff="${2:?file.dff}"; secs="${3:-12}"; shift 3 2>/dev/null || shift $#
backends=("$@"); [ ${#backends[@]} -eq 0 ] && backends=(Vulkan Gallium OGL)
runs="${RUNS:-3}"
commit="$(git -C "$here" rev-parse --short HEAD 2>/dev/null || echo nocommit)"
name="$(basename "$dff" .dff)"
out="$here/validation/results/$commit/${RESULT_HOST:-local}/bench_$name"; mkdir -p "$out"
"$here/scripts/collect_env.sh" > "$out/env.txt"
label="${BENCH_LABEL:-}"
# Append, never overwrite: several invocations (zink, another GPU) share one folder.
{ echo "# $(date -Iseconds) dff=$name seconds=$secs runs=$runs EMUG_DRIVER=${EMUG_DRIVER:-auto}" \
       "label=${label:-none} MESA_LOADER_DRIVER_OVERRIDE=${MESA_LOADER_DRIVER_OVERRIDE:-} VK_ICD_FILENAMES=${VK_ICD_FILENAMES:-}"; } >> "$out/summary.txt"
for b in "${backends[@]}"; do
  for r in $(seq 1 "$runs"); do
    user="$(mktemp -d)"; mkdir -p "$user/Config"
    printf '[Core]\nEmulationSpeed = 0.0\n' > "$user/Config/Dolphin.ini"
    printf '[Hardware]\nVSync = False\n' > "$user/Config/GFX.ini"
    DOLPHIN_PERF_LOG=1 USER_DIR="$user" "$here/scripts/run_dolphin.sh" "$bin" "$dff" "$secs" "$b" \
      > "$out/${b}${label:+_$label}_$r.log" 2>&1
    line="$(grep -ah '^perf-summary' "$out/${b}${label:+_$label}_$r.log" | tail -1)"
    echo "${label:+[$label] }${line:-$b run $r: no summary (see ${b}${label:+_$label}_$r.log)}" | tee -a "$out/summary.txt"
    rm -rf "$user"
  done
done
echo "results in $out"
