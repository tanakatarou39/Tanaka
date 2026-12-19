#!/usr/bin/env bash
# Build the test .dol files. Needs binutils-powerpc-linux-gnu.
# Usage: tests/dol/build.sh OUT_DIR
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; out="${1:?out dir}"; mkdir -p "$out"
for s in "$here"/*.S; do
  n="$(basename "$s" .S)"
  powerpc-linux-gnu-as -mregnames -mgekko -o "$out/$n.o" "$s" 2>/dev/null || \
    powerpc-linux-gnu-as -mregnames -o "$out/$n.o" "$s"
  powerpc-linux-gnu-objcopy -O binary -j .text "$out/$n.o" "$out/$n.bin"
  python3 "$here/make_dol.py" "$out/$n.bin" "$out/$n.dol"
done
