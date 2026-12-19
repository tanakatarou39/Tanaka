#!/usr/bin/env bash
# Get the pinned Mesa tree (scripts/mesa_pin.env) into DIR, or move an existing
# checkout there to the pinned commit. Only history near the pin is fetched.
# Usage: scripts/fetch_mesa.sh DIR
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
dir="${1:?target dir}"
. "$here/scripts/mesa_pin.env"
if [ ! -d "$dir/.git" ]; then
  git init -q "$dir"
  git -C "$dir" remote add origin "$MESA_GIT_URL"
fi
if ! git -C "$dir" cat-file -e "$MESA_COMMIT^{commit}" 2>/dev/null; then
  git -C "$dir" fetch -q --depth 50 origin "$MESA_GIT_BRANCH"
  git -C "$dir" cat-file -e "$MESA_COMMIT^{commit}" 2>/dev/null ||
    git -C "$dir" fetch -q --depth 50 origin "$MESA_COMMIT"
fi
# the overlay writes into the tree; put back tracked files the overlay changed
git -C "$dir" checkout -q -f "$MESA_COMMIT"
echo "Mesa $(cat "$dir/VERSION") at $(git -C "$dir" rev-parse --short HEAD) in $dir"
