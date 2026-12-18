#!/bin/sh
# contact.sh <snap dir> [out png] — a contact sheet of the host test's snaps (from Recur's tools/contact.sh).
#
# Tiles the 12 looks' snaps (<snap dir>/look_<id>.ppm, written by `og_host_test ... looks_render`) at
# 320x180, 4 columns, each labelled with the look (all at the default Detail, standard), then a row of the
# transition snaps (grass -> poppy at +1, +2 and +3 s: transition_<n>s.ppm), then a row comparing standard
# against full Detail for poppy and canopy (look_<id>_full.ppm) as 1:1 pixel crops, to judge the softness. Needs ffmpeg. Labels use ffmpeg's drawtext with a system font
# when this ffmpeg has drawtext, otherwise a small built-in pixel font. The out png defaults to
# <snap dir>/contact.png.
#
#   sh tools/contact.sh out/            # out/contact.png from the snaps in out/
#   sh tools/contact.sh build/host out/contact.png
set -eu

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
	echo "usage: $0 <snap dir> [out png]" >&2
	exit 2
fi
snaps=${1%/}
out=${2:-$snaps/contact.png}
command -v ffmpeg >/dev/null 2>&1 || {
	echo "contact.sh: ffmpeg not found" >&2
	exit 1
}

LOOKS="frost lichen roots tide grass canopy fern oldgrowth meadow poppy iris bluebonnet"
TRANS="1 2 3"
TW=320
TH=180
COLS=4

tmp=$(mktemp -d "${TMPDIR:-/tmp}/og-contact.XXXXXX")
trap 'rm -rf "$tmp"' EXIT

# a font for drawtext, if this ffmpeg has drawtext at all
font=""
if ffmpeg -hide_banner -filters 2>/dev/null | grep -q ' drawtext '; then
	for f in /System/Library/Fonts/SFNSMono.ttf /System/Library/Fonts/Supplemental/Arial.ttf \
		/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf /usr/share/fonts/TTF/DejaVuSansMono.ttf \
		/c/Windows/Fonts/consola.ttf; do
		if [ -f "$f" ]; then
			font=$f
			break
		fi
	done
fi
if [ -n "$font" ]; then
	echo "contact.sh: labels with drawtext ($font)"
else
	echo "contact.sh: labels with the built-in pixel font (no drawtext or no system font)"
fi

# label <text> <out.ppm>: white 5x7 pixel-font text (scaled 2x) on a black box, as an ASCII PPM
label() {
	printf '%s\n' "$1" | tr '[:lower:]' '[:upper:]' | awk -v out="$2" '
	BEGIN {
		g["A"]="01110 10001 10001 11111 10001 10001 10001"; g["B"]="11110 10001 10001 11110 10001 10001 11110"
		g["C"]="01110 10001 10000 10000 10000 10001 01110"; g["D"]="11110 10001 10001 10001 10001 10001 11110"
		g["E"]="11111 10000 10000 11110 10000 10000 11111"; g["F"]="11111 10000 10000 11110 10000 10000 10000"
		g["G"]="01110 10001 10000 10111 10001 10001 01111"; g["H"]="10001 10001 10001 11111 10001 10001 10001"
		g["I"]="01110 00100 00100 00100 00100 00100 01110"; g["J"]="00111 00010 00010 00010 00010 10010 01100"
		g["K"]="10001 10010 10100 11000 10100 10010 10001"; g["L"]="10000 10000 10000 10000 10000 10000 11111"
		g["M"]="10001 11011 10101 10101 10001 10001 10001"; g["N"]="10001 10001 11001 10101 10011 10001 10001"
		g["O"]="01110 10001 10001 10001 10001 10001 01110"; g["P"]="11110 10001 10001 11110 10000 10000 10000"
		g["Q"]="01110 10001 10001 10001 10101 10010 01101"; g["R"]="11110 10001 10001 11110 10100 10010 10001"
		g["S"]="01111 10000 10000 01110 00001 00001 11110"; g["T"]="11111 00100 00100 00100 00100 00100 00100"
		g["U"]="10001 10001 10001 10001 10001 10001 01110"; g["V"]="10001 10001 10001 10001 10001 01010 00100"
		g["W"]="10001 10001 10001 10101 10101 10101 01010"; g["X"]="10001 10001 01010 00100 01010 10001 10001"
		g["Y"]="10001 10001 01010 00100 00100 00100 00100"; g["Z"]="11111 00001 00010 00100 01000 10000 11111"
		g["0"]="01110 10001 10011 10101 11001 10001 01110"; g["1"]="00100 01100 00100 00100 00100 00100 01110"
		g["2"]="01110 10001 00001 00010 00100 01000 11111"; g["3"]="11111 00010 00100 00010 00001 10001 01110"
		g["4"]="00010 00110 01010 10010 11111 00010 00010"; g["5"]="11111 10000 11110 00001 00001 10001 01110"
		g["6"]="00110 01000 10000 11110 10001 10001 01110"; g["7"]="11111 00001 00010 00100 01000 01000 01000"
		g["8"]="01110 10001 10001 01110 10001 10001 01110"; g["9"]="01110 10001 10001 01111 00001 00010 01100"
		g["+"]="00000 00100 00100 11111 00100 00100 00000"; g["-"]="00000 00000 00000 11111 00000 00000 00000"
		g[">"]="10000 01000 00100 00010 00100 01000 10000"; g[" "]="00000 00000 00000 00000 00000 00000 00000"
	}
	{
		s = $0; n = length(s); sc = 2; pad = 4
		w = n * 6 * sc - sc + 2 * pad; h = 7 * sc + 2 * pad
		printf "P3\n%d %d\n255\n", w, h > out
		for (y = 0; y < h; y++) {
			line = ""
			for (x = 0; x < w; x++) {
				on = 0
				gx = int((x - pad) / sc); gy = int((y - pad) / sc)
				if (x >= pad && y >= pad && gy < 7) {
					ci = int(gx / 6); cx = gx % 6
					if (ci < n && cx < 5) {
						ch = substr(s, ci + 1, 1)
						if (!(ch in g)) ch = " "
						split(g[ch], rows, " ")
						on = substr(rows[gy + 1], cx + 1, 1) == "1"
					}
				}
				line = line (on ? "255 255 255 " : "0 0 0 ")
			}
			print line > out
		}
	}'
}

# tile <snap.ppm> <text> <out.png>: one labelled 320x180 tile (black with the name when the snap is missing)
tile() {
	if [ -f "$1" ]; then
		set -- "$1" "$2" "$3" -i "$1"
		base="[0]${TILEVF:-scale=${TW}:${TH}:flags=area},format=rgb24"
	else
		echo "contact.sh: no $1, leaving its tile black" >&2
		set -- "$1" "$2" "$3" -f lavfi -i "color=black:s=${TW}x${TH}"
		base="[0]format=rgb24"
	fi
	# $4.. are the ffmpeg input arguments, kept as separate words so paths with spaces work
	text=$2
	dest=$3
	shift 3
	if [ -n "$font" ]; then
		ffmpeg -loglevel error -y "$@" -frames:v 1 -vf "${base#\[0\]},drawtext=fontfile='$font':text='$text':x=8:y=h-th-10:fontsize=18:fontcolor=white:box=1:boxcolor=black@0.75:boxborderw=5" "$dest"
	else
		label "$text" "$tmp/label.ppm"
		ffmpeg -loglevel error -y "$@" -i "$tmp/label.ppm" -frames:v 1 \
			-filter_complex "$base[b];[b][1]overlay=6:H-h-6,format=rgb24" "$dest"
	fi
}

n=0
for l in $LOOKS; do
	tile "$snaps/look_$l.ppm" "$l" "$tmp/t$(printf %03d $n).png"
	n=$((n + 1))
done
for t in $TRANS; do
	tile "$snaps/transition_${t}s.ppm" "grass > poppy +${t}s" "$tmp/t$(printf %03d $n).png"
	n=$((n + 1))
done
# fill the transition row, then standard vs full detail
while [ $((n % COLS)) -ne 0 ]; do
	ffmpeg -loglevel error -y -f lavfi -i "color=black:s=${TW}x${TH}" -frames:v 1 "$tmp/t$(printf %03d $n).png"
	n=$((n + 1))
done
# 1:1 pixel crops (a 320x180 window right of and below the centre) so the softness shows
TILEVF="crop=${TW}:${TH}:(iw/2)+80:(ih/2)+40"
for l in poppy canopy; do
	tile "$snaps/look_$l.ppm" "$l standard 1-1" "$tmp/t$(printf %03d $n).png"
	n=$((n + 1))
	tile "$snaps/look_${l}_full.ppm" "$l full 1-1" "$tmp/t$(printf %03d $n).png"
	n=$((n + 1))
done
TILEVF=""
# fill the last row
while [ $((n % COLS)) -ne 0 ]; do
	ffmpeg -loglevel error -y -f lavfi -i "color=black:s=${TW}x${TH}" -frames:v 1 "$tmp/t$(printf %03d $n).png"
	n=$((n + 1))
done
rows=$((n / COLS))
mkdir -p "$(dirname "$out")"
ffmpeg -loglevel error -y -framerate 1 -i "$tmp/t%03d.png" -frames:v 1 -vf "tile=${COLS}x${rows}" "$out"
echo "contact.sh: wrote $out ($n tiles, ${COLS}x${rows})"
