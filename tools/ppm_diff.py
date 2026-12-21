#!/usr/bin/env python3
"""Per-frame pixel diff of two sets of same-size frames (binary PPM P6, or PNG via macOS `sips`).

  python3 tools/ppm_diff.py A_pattern B_pattern count     e.g. ref/ref_%d.ppm out/compile_draw_%d.ppm 19

Prints one row per index: differing pixels (%), mean absolute difference per channel (/255) and the largest
channel difference. Missing frames are reported, not fatal. Exit 0 always: thresholds belong to the caller."""
import os, subprocess, sys, tempfile

def load(path):
    if not path.endswith('.ppm'):
        tmp = tempfile.NamedTemporaryFile(suffix='.bmp', delete=False).name
        subprocess.run(['sips', '-s', 'format', 'bmp', path, '--out', tmp], check=True, capture_output=True)
        return load_bmp(tmp)
    d = open(path, 'rb').read()
    tok, i = [], 0
    while len(tok) < 4:  # P6 w h maxval
        while d[i:i + 1].isspace(): i += 1
        j = i
        while not d[j:j + 1].isspace(): j += 1
        tok.append(d[i:j]); i = j
    w, h = int(tok[1]), int(tok[2])
    return w, h, d[i + 1:i + 1 + w * h * 3]

def load_bmp(path):  # 24/32-bit BMP as written by sips, rows bottom-up unless height < 0
    d = open(path, 'rb').read()
    off = int.from_bytes(d[10:14], 'little'); w = int.from_bytes(d[18:22], 'little', signed=True)
    h = int.from_bytes(d[22:26], 'little', signed=True); bpp = int.from_bytes(d[28:30], 'little') // 8
    row = (w * bpp + 3) & ~3; out = bytearray()
    for y in range(abs(h)):
        r = d[off + (abs(h) - 1 - y if h > 0 else y) * row:][:w * bpp]
        for x in range(w): out += bytes((r[x * bpp + 2], r[x * bpp + 1], r[x * bpp]))
    return w, abs(h), bytes(out)

def main():
    if len(sys.argv) != 4:
        print(__doc__); sys.exit(2)
    a_pat, b_pat, n = sys.argv[1], sys.argv[2], int(sys.argv[3])
    print('%3s %10s %12s %5s' % ('i', 'differ %', 'MAD /255', 'max'))
    for i in range(n):
        pa, pb = a_pat % i, b_pat % i
        if not (os.path.exists(pa) and os.path.exists(pb)):
            print('%3d  missing %s' % (i, pa if not os.path.exists(pa) else pb)); continue
        wa, ha, a = load(pa); wb, hb, b = load(pb)
        if (wa, ha) != (wb, hb):
            print('%3d  size %dx%d vs %dx%d' % (i, wa, ha, wb, hb)); continue
        diff = tot = mx = 0
        for k in range(0, len(a), 3):
            d0, d1, d2 = abs(a[k] - b[k]), abs(a[k + 1] - b[k + 1]), abs(a[k + 2] - b[k + 2])
            s = d0 + d1 + d2
            if s:
                diff += 1; tot += s; mx = max(mx, d0, d1, d2)
        print('%3d %10.3f %12.4f %5d' % (i, 100.0 * diff / (wa * ha), tot / (wa * ha * 3.0), mx))

main()
