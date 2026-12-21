#!/usr/bin/env python3
"""Per-frame pixel diff of two sets of same-size frames (binary PPM P6, or 8-bit RGB/RGBA PNG).

  python3 tools/ppm_diff.py A_pattern B_pattern count [--labels FILE] [--limit L]
      e.g. out/parity/ref_%d.png out/parity/parity_%d.ppm 18 --labels out/parity/labels.txt --limit 0.02

Prints one row per index: differing pixels (%), mean absolute difference per channel (0..1 and /255) and the
largest channel difference. --labels: one label per index (line i), and a second table with each label's
mean absolute difference (the mean over its frames, which are the same size) and its worst frame.
--limit L: exit 1 when any label's mean absolute difference (or, without --labels, any frame's) is above L
(0..1), or when a frame is missing or a different size. Without --limit the exit is 0."""
import os, struct, sys, zlib


def load_ppm(path):
    d = open(path, 'rb').read()
    tok, i = [], 0
    while len(tok) < 4:  # P6 w h maxval
        while d[i:i + 1].isspace(): i += 1
        j = i
        while not d[j:j + 1].isspace(): j += 1
        tok.append(d[i:j]); i = j
    w, h = int(tok[1]), int(tok[2])
    return w, h, d[i + 1:i + 1 + w * h * 3]


def load_png(path):  # 8-bit, colour type 2 (RGB) or 6 (RGBA), not interlaced
    d = open(path, 'rb').read()
    if d[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('%s: not a PNG' % path)
    i, idat, w = 8, b'', 0
    while i < len(d):
        n, t = struct.unpack('>I4s', d[i:i + 8])
        body = d[i + 8:i + 8 + n]
        if t == b'IHDR':
            w, h, depth, ctype, _, _, inter = struct.unpack('>IIBBBBB', body)
            if depth != 8 or ctype not in (2, 6) or inter:
                raise ValueError('%s: only 8-bit RGB/RGBA non-interlaced PNG' % path)
            bpp = 3 if ctype == 2 else 4
        elif t == b'IDAT':
            idat += body
        i += 12 + n
    raw = zlib.decompress(idat)
    stride = w * bpp
    out, prev = bytearray(), bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1: line[x] = (line[x] + a) & 255
            elif f == 2: line[x] = (line[x] + b) & 255
            elif f == 3: line[x] = (line[x] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        if bpp == 3:
            out += line
        else:
            for x in range(w): out += line[x * 4:x * 4 + 3]
    return w, h, bytes(out)


def load(path):
    return load_png(path) if path.lower().endswith('.png') else load_ppm(path)


def main():
    args, labels_file, limit = [], None, None
    it = iter(sys.argv[1:])
    for a in it:
        if a == '--labels': labels_file = next(it)
        elif a == '--limit': limit = float(next(it))
        else: args.append(a)
    if len(args) != 3:
        print(__doc__); sys.exit(2)
    a_pat, b_pat, n = args[0], args[1], int(args[2])
    labels = [l.strip() for l in open(labels_file)] if labels_file else None
    bad = 0
    mads = {}
    print('%3s %-28s %10s %10s %9s %5s' % ('i', 'label', 'differ %', 'MAD 0..1', 'MAD /255', 'max'))
    for i in range(n):
        lab = labels[i] if labels and i < len(labels) else ''
        pa, pb = a_pat % i, b_pat % i
        if not (os.path.exists(pa) and os.path.exists(pb)):
            print('%3d %-28s missing %s' % (i, lab, pa if not os.path.exists(pa) else pb)); bad += 1; continue
        wa, ha, a = load(pa); wb, hb, b = load(pb)
        if (wa, ha) != (wb, hb):
            print('%3d %-28s size %dx%d vs %dx%d' % (i, lab, wa, ha, wb, hb)); bad += 1; continue
        diff = tot = mx = 0
        for k in range(0, len(a), 3):
            d0, d1, d2 = abs(a[k] - b[k]), abs(a[k + 1] - b[k + 1]), abs(a[k + 2] - b[k + 2])
            s = d0 + d1 + d2
            if s:
                diff += 1; tot += s; mx = max(mx, d0, d1, d2)
        mad = tot / (wa * ha * 3.0)
        mads.setdefault(lab, []).append((mad / 255.0, i))
        over = limit is not None and not labels and mad / 255.0 > limit
        bad += over
        print('%3d %-28s %10.3f %10.5f %9.4f %5d%s' % (i, lab, 100.0 * diff / (wa * ha), mad / 255.0, mad, mx,
                                                       '  <- over' if over else ''))
    if labels:
        print('\n%-28s %7s %10s %12s' % ('label', 'frames', 'MAD 0..1', 'worst frame'))
        for lab, v in mads.items():
            m = sum(x for x, _ in v) / len(v)
            w = max(v)
            over = limit is not None and m > limit
            bad += over
            print('%-28s %7d %10.5f %8.5f (%d)%s' % (lab, len(v), m, w[0], w[1], '  <- over' if over else ''))
    if limit is not None:
        print('\n%s: %d over the %.3f limit or unreadable' % ('FAIL' if bad else 'PASS', bad, limit))
        sys.exit(1 if bad else 0)


main()
