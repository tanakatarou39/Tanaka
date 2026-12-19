#!/usr/bin/env bash
# Where does the emulation thread spend its CPU time? Records one backend on one FIFO log
# with perf (speed limit off, no frame dumping) and prints, for the busiest thread:
# time by library, the top functions, and the callers of the top libc copy routines.
# Usage: scripts/profile_dff.sh DOLPHIN_BIN FILE.dff [SECONDS] [BACKEND]
#   env: PERF (perf binary, default: perf on PATH), EMUG_DRIVER / EMUG_THREADED for Gallium,
#        BENCH_LABEL (goes into the file names)
# Output: validation/results/<commit>/<host>/profile_<name>/<backend>[_label].{data,txt}
# Needs perf (Debian: linux-perf). Without root, kernel.perf_event_paranoid must be <= 2.
set -uo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
bin="${1:?dolphin-emu-nogui}"; dff="${2:?file.dff}"; secs="${3:-8}"; backend="${4:-Gallium}"
perf="${PERF:-perf}"
command -v "$perf" >/dev/null || { echo "perf not found (set PERF=...)"; exit 2; }
commit="$(git -C "$here" rev-parse --short HEAD 2>/dev/null || echo nocommit)"
name="$(basename "$dff" .dff)"; label="${BENCH_LABEL:-}"
out="$here/validation/results/$commit/${RESULT_HOST:-local}/profile_$name"; mkdir -p "$out"
base="$out/${backend}${label:+_$label}"
user="$(mktemp -d)"; mkdir -p "$user/Config"
printf '[Core]\nEmulationSpeed = 0.0\n' > "$user/Config/Dolphin.ini"
printf '[Hardware]\nVSync = False\n' > "$user/Config/GFX.ini"
timeout -s INT "$secs" "$perf" record -F 499 --call-graph dwarf,16384 -o "$base.data" -- \
  "$bin" -p headless -v "$backend" -e "$dff" -u "$user" > "$base.run.log" 2>&1
rm -rf "$user"
{
  echo "# $(date -Iseconds) backend=$backend dff=$name label=${label:-none} EMUG_DRIVER=${EMUG_DRIVER:-auto} EMUG_THREADED=${EMUG_THREADED:-0}"
  echo "## threads"
  "$perf" report -i "$base.data" --no-children -g none --sort pid,comm --stdio 2>/dev/null | grep -v '^#' | grep . | head -10
  tid="$("$perf" report -i "$base.data" --no-children -g none --sort pid,comm --stdio 2>/dev/null \
         | grep -v '^#' | grep . | head -1 | awk '{print $2}' | cut -d: -f1)"
  echo "## busiest thread $tid: by library"
  "$perf" report -i "$base.data" --no-children -g none --tid "$tid" --percentage relative --sort dso --stdio 2>/dev/null | grep -v '^#' | grep . | head -10
  echo "## busiest thread: top functions (self)"
  "$perf" report -i "$base.data" --no-children -g none --tid "$tid" --percentage relative --sort dso,sym --stdio 2>/dev/null | grep -v '^#' | grep . | head -40
  echo "## busiest thread: top functions (with callees)"
  "$perf" report -i "$base.data" --children -g none --tid "$tid" --percentage relative --sort sym --stdio 2>/dev/null | grep -v '^#' | grep . | head -60
  echo "## callers of memcpy/memmove"
  "$perf" report -i "$base.data" --no-children --tid "$tid" --percentage relative --sort sym --symbol-filter=mem -g caller,2,callee,function,percent --stdio 2>/dev/null | grep -v '^#' | grep . | head -80
} > "$base.txt"
echo "report: $base.txt"
