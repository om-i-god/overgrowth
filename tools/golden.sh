#!/bin/sh
# golden.sh [plugin] — regenerate tests/golden/gl_<i>.png: the Draw technique on OpenGL (this Mac) at
# 480x270 for each state of tools/parity_states.txt (`og_host_test ... compile` with OG_PIXEL_STATES).
#
# Windows CI draws the same states under D3D11 (compile_draw_<i>.ppm) and fails when any frame's mean
# absolute difference from its golden is over 0.003 (tools/ppm_diff.py), so the two shader paths that are
# kept in sync by hand in data/effects/pixel.effect (the OpenGL march()/reflMarch() and the D3D11 shared
# loop) cannot drift apart unnoticed. Run this after any intended change to the picture (and check it
# against the reference first: sh tools/parity.sh), then commit tests/golden. Never while OBS is open.
#
#   sh tools/golden.sh                    # build/overgrowth.plugin
set -eu
# the host skips itself while OBS is open; stop here rather than go on with an earlier run's frames
if [ -z "${OG_HOST_WITH_OBS:-}" ] && pgrep -x OBS >/dev/null 2>&1; then
  echo "OBS is open; quit it first (OG_HOST_WITH_OBS=1 runs anyway)" >&2
  exit 77
fi
root=$(cd "$(dirname "$0")/.." && pwd)
plugin=${1:-$root/build/overgrowth.plugin}
host=${OG_HOST_TEST:-$root/build/og_host_test}
out=$root/out/golden
gold=$root/tests/golden
if pgrep -x OBS >/dev/null; then
	echo "golden.sh: OBS is running; quit it first" >&2
	exit 1
fi
mkdir -p "$out" "$gold"
rm -f "$out"/compile_draw_*.ppm "$gold"/gl_*.png
(cd "$root" && OG_NO_BUDGET=1 OG_PIXEL_STATES="@$root/tools/parity_states.txt" "$host" "$plugin" "$out" compile) |
	grep -E '^(PASS|FAIL)' || true
n=$(grep -c . "$root/tools/parity_states.txt")
i=0
while [ "$i" -lt "$n" ]; do
	ffmpeg -loglevel error -y -i "$out/compile_draw_$i.ppm" -frames:v 1 "$gold/gl_$i.png"
	i=$((i + 1))
done
echo "golden.sh: wrote $n frames to tests/golden"
