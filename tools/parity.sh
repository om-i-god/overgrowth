#!/bin/sh
# parity.sh [plugin] — the plugin against the reference mockup, through og_view (the source as OBS draws it).
#
# 12 combos (3 times x 2 seasons x 2 weathers) spread over all 18 places: state i is place i in combo i % 12,
# frozen at t = 10 + 7 i. tools/parity.mjs renders the reference (headless Chrome, out/parity/ref_<i>.png),
# `og_host_test ... parity` renders the plugin's source at Pixel 480 (out/parity/parity_<i>.ppm), and
# tools/ppm_diff.py compares them: each combo's mean absolute difference (0..1, over its places) must be
# <= LIMIT (0.02). Exits non-zero when a combo is over or a frame is missing. Contact sheet: out/parity.png,
# two states per row, each as reference | plugin | |difference| x 4. Needs node >= 22, Google Chrome (or
# CHROME=), python3 and ffmpeg; never run it while OBS is open (it draws on the GPU).
#
#   sh tools/parity.sh                         # build/overgrowth.plugin
#   sh tools/parity.sh path/to/overgrowth.plugin
set -eu
# the host skips itself while OBS is open; stop here rather than go on with an earlier run's frames
if [ -z "${OG_HOST_WITH_OBS:-}" ] && pgrep -x OBS >/dev/null 2>&1; then
  echo "OBS is open; quit it first (OG_HOST_WITH_OBS=1 runs anyway)" >&2
  exit 77
fi

root=$(cd "$(dirname "$0")/.." && pwd)
plugin=${1:-$root/build/overgrowth.plugin}
host=${OG_HOST_TEST:-$root/build/og_host_test}
out=$root/out/parity
sheet=$root/out/parity.png
LIMIT=0.02

mkdir -p "$out"
rm -f "$out"/ref_*.png "$out"/parity_*.ppm

# combo c: time {day, golden, night}[c / 4], season {summer, winter}[(c / 2) % 2], weather {clear, rain}[c % 2]
awk 'BEGIN {
	split("1 2 4", T, " "); split("day golden night", TN, " ")
	split("1 3", S, " "); split("summer winter", SN, " ")
	split("0 2", W, " "); split("clear rain", WN, " ")
	for (i = 0; i < 18; i++) {
		c = i % 12; ti = int(c / 4) + 1; si = int(c / 2) % 2 + 1; wi = c % 2 + 1
		printf "%d,%d,%d,%d,%d\n", i, T[ti], S[si], W[wi], 10 + 7 * i > "'"$out"'/states.txt"
		printf "%s/%s/%s\n", TN[ti], SN[si], WN[wi] > "'"$out"'/labels.txt"
	}
}'
n=$(wc -l <"$out/states.txt" | tr -d ' ')

echo "parity.sh: reference ($n states)"
node "$root/tools/parity.mjs" "$out" "$out/states.txt"
echo "parity.sh: plugin"
OG_PARITY_STATES="@$out/states.txt" "$host" "$plugin" "$out" parity | grep -E '^(PASS|FAIL)|compiled' || true

status=0
python3 "$root/tools/ppm_diff.py" "$out/ref_%d.png" "$out/parity_%d.ppm" "$n" --labels "$out/labels.txt" \
	--limit "$LIMIT" || status=1

# contact sheet: reference | plugin | |difference| x 4 per state, two states per row
tmp=$(mktemp -d "${TMPDIR:-/tmp}/og-parity.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
i=0
while [ "$i" -lt "$n" ]; do
	if [ -f "$out/ref_$i.png" ] && [ -f "$out/parity_$i.ppm" ]; then
		ffmpeg -loglevel error -y -i "$out/ref_$i.png" -i "$out/parity_$i.ppm" -filter_complex \
			"[0]format=gbrp,split[a][a2];[1]format=gbrp,split[b][b2];[a2][b2]blend=all_mode=difference,lutrgb=r=val*4:g=val*4:b=val*4,format=gbrp[d];[a][b][d]hstack=3,format=rgb24" \
			-frames:v 1 "$tmp/s$(printf %03d "$i").png"
	else
		ffmpeg -loglevel error -y -f lavfi -i "color=black:s=1440x270" -frames:v 1 "$tmp/s$(printf %03d "$i").png"
	fi
	i=$((i + 1))
done
rows=$(((n + 1) / 2))
ffmpeg -loglevel error -y -framerate 1 -i "$tmp/s%03d.png" -frames:v 1 -vf "tile=2x$rows" "$sheet"
echo "parity.sh: contact sheet $sheet (state i = place i; reference | plugin | diff x4)"
exit $status
