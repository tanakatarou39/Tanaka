#!/usr/bin/env bash
# Run the triangle test on several drivers and save images, timings, env.
# Usage: scripts/run_triangle.sh TEST_DIR [drivers...]   (default: hw llvmpipe softpipe)
set -uo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
tdir="${1:?dir with triangle + .spv}"; shift
drivers=("$@"); [ ${#drivers[@]} -eq 0 ] && drivers=(hw llvmpipe softpipe)
commit="$(git -C "$here" rev-parse --short HEAD 2>/dev/null || echo nocommit)"
out="$here/validation/results/$commit/${RESULT_HOST:-local}/triangle"; mkdir -p "$out"
"$here/scripts/collect_env.sh" > "$out/env.txt"
status=0
for d in "${drivers[@]}"; do
  for thr in 0 1; do
    tag="${d}_thr${thr}"
    EMUG_THREADED=$thr "$tdir/triangle" --driver "$d" --shaders "$tdir" \
      --out "$out/$tag.ppm" --json "$out/$tag.json" --bench-draws ${BENCH_DRAWS:-200000} > "$out/$tag.log" 2>&1
    rc=$?; echo "$tag exit=$rc"; [ $rc -ne 0 ] && status=1
  done
done
ref="$out/llvmpipe_thr0.ppm"
for f in "$out"/*.ppm; do
  [ "$f" = "$ref" ] && continue
  echo "compare $(basename "$f") vs llvmpipe: $(python3 -I "$here/scripts/compare_images.py" "$f" "$ref" --tol 2)"
done | tee "$out/compare.txt"
echo "results in $out"
exit $status
