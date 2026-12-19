#!/usr/bin/env bash
# Copy the emugallium frontend into a Mesa source tree and hook it into meson.
# Usage: scripts/apply_overlay.sh /path/to/mesa-25.2.8
# Idempotent: running it twice is fine.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
mesa="${1:?mesa source dir}"
. "$here/scripts/mesa_pin.env"
have="$(cat "$mesa/VERSION")"
if [ "$have" != "$MESA_VERSION" ]; then
  echo "error: Mesa tree is $have, this overlay is pinned to $MESA_VERSION" >&2
  exit 1
fi
cp -r "$here/mesa-overlay/." "$mesa/"
cp "$here/include/emugallium.h" "$mesa/src/gallium/frontends/emugallium/"
# meson option
grep -q "'emugallium'" "$mesa/meson.options" || cat >> "$mesa/meson.options" <<'OPT'

option(
  'emugallium',
  type : 'boolean',
  value : false,
  description : 'Build libemugallium (dolphin-gallium overlay)',
)
OPT
# hook into src/gallium/meson.build (after the teflon block)
grep -q "frontends/emugallium" "$mesa/src/gallium/meson.build" || cat >> "$mesa/src/gallium/meson.build" <<'HOOK'

if get_option('emugallium')
  subdir('frontends/emugallium')
  subdir('targets/emugallium')
endif
HOOK
echo "overlay applied to $mesa"
