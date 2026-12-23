"""How far the picture moves sideways from one saved frame to the next, band by band.

    python tools/shotshift.py DIR [--band NAME:Y0:Y1 ...] [--range 40]

Reads the 24-bit BMPs in DIR in name order (--fps-shots writes NNN_stepS_tT.bmp) and, for each
horizontal band of rows, finds the sideways shift (in pixels, -range..range) that best lines each
frame up with the one before (least mean absolute difference of grey levels). Printed per frame,
so uneven motion shows: with --fps, steady motion should give steady shifts between frames, not a
jump at each step (a band drawn at the steps' rate moves in 30 Hz jumps).

The default bands suit the race camera at 640x480: the sky (rows 20-90) and the scenery at the
horizon (rows 150-210).
"""
import argparse
import glob
import os
import struct
import sys


def read_bmp(path):
    with open(path, "rb") as f:
        data = f.read()
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    if bpp != 24:
        raise SystemExit(f"{path}: {bpp} bits a pixel, not 24")
    pitch = (w * 3 + 3) & ~3
    rows = []
    for y in range(abs(h)):
        src = y if h < 0 else abs(h) - 1 - y
        r = data[off + src * pitch: off + src * pitch + w * 3]
        rows.append([(r[i] + 2 * r[i + 1] + r[i + 2]) >> 2 for i in range(0, w * 3, 3)])
    return w, rows


def band_shift(a, b, y0, y1, rng):
    w = len(a[0])
    best = None
    for s in range(-rng, rng + 1):
        tot = n = 0
        for y in range(y0, y1, 2):
            ra, rb = a[y], b[y]
            for x in range(max(0, -s) + rng, min(w, w - s) - rng, 2):
                tot += abs(ra[x] - rb[x + s])
                n += 1
        d = tot / n
        if best is None or d < best[0]:
            best = (d, s)
    return best[1], best[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir")
    ap.add_argument("--band", action="append", default=[])
    ap.add_argument("--range", type=int, default=40)
    args = ap.parse_args()
    bands = []
    for b in args.band or ["sky:20:90", "scenery:150:210"]:
        name, y0, y1 = b.split(":")
        bands.append((name, int(y0), int(y1)))
    files = sorted(glob.glob(os.path.join(args.dir, "*.bmp")))
    if len(files) < 2:
        raise SystemExit("need two frames or more")
    prev = read_bmp(files[0])[1]
    print("frame".ljust(28) + "".join(f"{n:>16}" for n, _, _ in bands))
    for path in files[1:]:
        cur = read_bmp(path)[1]
        cols = []
        for _, y0, y1 in bands:
            s, d = band_shift(prev, cur, y0, y1, args.range)
            cols.append(f"{s:>+6d} ({d:5.1f})")
        print(os.path.basename(path).ljust(28) + "".join(f"{c:>16}" for c in cols))
        prev = cur
    return 0


if __name__ == "__main__":
    sys.exit(main())
