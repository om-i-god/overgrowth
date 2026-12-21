#!/bin/sh
# Lint OBS .effect files for constructs that compile on one backend only (OBS turns effects into
# GLSL on macOS and HLSL/D3D11 on Windows). Exits 1 on any hit.
#   sh tools/effect_lint.sh data/effects/*.effect
# Comments (// ...) are stripped before matching.

[ $# -gt 0 ] || { echo "usage: $0 file.effect ..." >&2; exit 2; }

status=0
check() { # file, regex, message
	hits=$(sed 's|//.*$||' "$1" | grep -nE "$2")
	if [ -n "$hits" ]; then
		echo "$hits" | while IFS= read -r h; do echo "$1:$h: $3"; done
		status=1
	fi
}

for f in "$@"; do
	[ -r "$f" ] || { echo "$f: cannot read" >&2; status=1; continue; }
	check "$f" '(^|[^A-Za-z0-9_])atan[[:space:]]*\(' 'atan(y,x) is GLSL-only: use atan2'
	check "$f" '(^|[^A-Za-z0-9_])mat[234]([^A-Za-z0-9_]|$)' 'GLSL matrix type: write the float2 math out'
	check "$f" '(^|[^A-Za-z0-9_])float[23]x[23]([^A-Za-z0-9_]|$)' 'matrix maths: write the float2 math out'
	check "$f" '(^|[^A-Za-z0-9_])(int|uint|bool|float[234]?|half[234]?)[[:space:]]*\[[0-9[:space:]]*\][[:space:]]*\(' 'array constructor'
	check "$f" '(^|[^A-Za-z0-9_])(line|point|sample|triangle|centroid|precise|snorm|unorm)([^A-Za-z0-9_]|$)' 'identifier reserved in HLSL'
	check "$f" '(^|[^A-Za-z0-9_])(vec[234]|ivec[234]|mix|fract|dFdx|dFdy|texture|inversesqrt)([^A-Za-z0-9_]|$)' 'GLSL spelling: use the HLSL name'
	check "$f" '(^|[^A-Za-z0-9_])gl_[A-Za-z]' 'GLSL builtin'
	check "$f" '\[(unroll|loop|branch|flatten)[^]]*\]' 'HLSL attribute: passes through to GLSL verbatim'
	check "$f" '(^|[^A-Za-z0-9_])fmod[[:space:]]*\(' 'fmod becomes GLSL mod (differs for negatives)'
	check "$f" '(^|[^A-Za-z0-9_.])mod[[:space:]]*\(' 'GLSL mod: write x - y*floor(x/y) (pixel.effect: md())'
	check "$f" '(^|[^A-Za-z0-9_])(float|int|uint)[234][[:space:]]*\([[:space:]]*-?[0-9.]+[[:space:]]*\)' 'splat constructor float2(0): HLSL wants every component'
	check "$f" '^[[:space:]]*uniform[^;(]*\[' 'uniform array: OBS effects here use data textures (Load at texel centres)'
	check "$f" '^[[:space:]]*static[[:space:]]+([^c[:space:]]|c($|[^o])|co($|[^n])|con($|[^s])|cons($|[^t])|const[A-Za-z0-9_])' 'mutable static global: the OBS effect parser has no mutable globals (pass a struct)'
	check "$f" '(^|[^A-Za-z0-9_])(pass|technique|matrix|vector|string|compile|shared|register)[[:space:]]*[]=;,)<>+*/[-]' 'HLSL keyword used as an identifier'
done
exit $status
