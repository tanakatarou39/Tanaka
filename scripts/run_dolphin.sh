#!/usr/bin/env bash
# Run dolphin-emu-nogui headless on one file for a few seconds, then stop it cleanly.
# Usage: scripts/run_dolphin.sh DOLPHIN_BIN FILE(.dol/.dff) [SECONDS] [BACKEND]
#   env: EMUG_DRIVER (llvmpipe/softpipe/hw), USER_DIR (default /tmp/dolphin-user)
set -uo pipefail
bin="${1:?dolphin-emu-nogui}"; file="${2:?file}"; secs="${3:-10}"; backend="${4:-Gallium}"
user="${USER_DIR:-/tmp/dolphin-user}"; mkdir -p "$user/Config"
[ -f "$user/Config/Logger.ini" ] || cat > "$user/Config/Logger.ini" <<'INI'
[Options]
Verbosity = 4
WriteToFile = True
WriteToConsole = True
[Logs]
VIDEO = True
BOOT = True
CORE = True
FIFO = True
INI
"$bin" -u "$user" -p headless -v "$backend" -e "$file" &
pid=$!
sleep "$secs"
kill -INT $pid 2>/dev/null; sleep 5
if kill -0 $pid 2>/dev/null; then echo "run_dolphin: still running, sending a second stop" >&2; kill -INT $pid; sleep 3; fi
if kill -0 $pid 2>/dev/null; then echo "run_dolphin: did not stop, killing" >&2; kill -KILL $pid; fi
wait $pid; rc=$?; echo "run_dolphin: exit=$rc"; exit $rc
