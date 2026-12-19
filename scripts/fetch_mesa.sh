#!/usr/bin/env bash
# Get the pinned Mesa source tree.
# Usage: scripts/fetch_mesa.sh DEST_DIR
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
. "$here/scripts/mesa_pin.env"
dest="${1:?destination dir, e.g. ~/src/mesa-$MESA_VERSION}"
if [ -f "$dest/VERSION" ]; then
  echo "already present: $dest ($(cat "$dest/VERSION"))"; exit 0
fi
mkdir -p "$(dirname "$dest")"
if git clone --depth 1 --branch "$MESA_GIT_TAG" https://gitlab.freedesktop.org/mesa/mesa.git "$dest"; then
  :
else
  echo "git clone failed, trying the release tarball" >&2
  tmp="$(mktemp -d)"
  curl -fL -o "$tmp/mesa.tar.xz" "https://archive.mesa3d.org/mesa-$MESA_VERSION.tar.xz"
  sum="$(sha256sum "$tmp/mesa.tar.xz" | cut -d' ' -f1)"
  if [ "$sum" != "$MESA_TARBALL_SHA256" ]; then
    echo "warning: tarball sha256 $sum differs from the pinned $MESA_TARBALL_SHA256" >&2
    echo "         (the pin was taken from Ubuntu's orig tarball; report this, do not ignore it)" >&2
  fi
  mkdir -p "$dest"
  tar -xJf "$tmp/mesa.tar.xz" -C "$dest" --strip-components=1
  rm -rf "$tmp"
fi
test "$(cat "$dest/VERSION")" = "$MESA_VERSION" || { echo "error: wrong Mesa version" >&2; exit 1; }
echo "Mesa $MESA_VERSION ready in $dest"
