"""Where two saved frames differ, as a picture.

    python tools/shotdiff.py A.bmp B.bmp OUT.bmp [--gain 4]

Writes a grey BMP the size of the frames: each pixel the mean absolute difference of the two
frames' red, green and blue there, times the gain. For frames from --fps-shots: what moved between
two frames shown (what still moves at the steps' rate shows only across a step boundary).
"""
import argparse
import os
import struct
import sys


def read_bmp(path):
    with open(path, "rb") as f:
        data = f.read()
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    if struct.unpack_from("<H", data, 28)[0] != 24:
        raise SystemExit(f"{path}: not 24-bit")
    pitch = (w * 3 + 3) & ~3
    rows = []
    for y in range(abs(h)):
        src = y if h < 0 else abs(h) - 1 - y
        rows.append(data[off + src * pitch: off + src * pitch + w * 3])
    return w, abs(h), rows


def write_bmp(path, w, h, rows):
    pitch = (w * 3 + 3) & ~3
    body = b"".join(r + b"\0" * (pitch - len(r)) for r in reversed(rows))
    head = struct.pack("<2sIHHI", b"BM", 54 + len(body), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(body), 2835, 2835, 0, 0)
    with open(path, "wb") as f:
        f.write(head + info + body)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("out")
    ap.add_argument("--gain", type=float, default=4.0)
    args = ap.parse_args()
    w, h, ra = read_bmp(args.a)
    w2, h2, rb = read_bmp(args.b)
    if (w, h) != (w2, h2):
        raise SystemExit("the frames differ in size")
    out = []
    for y in range(h):
        a, b = ra[y], rb[y]
        row = bytearray(w * 3)
        for x in range(0, w * 3, 3):
            d = int((abs(a[x] - b[x]) + abs(a[x + 1] - b[x + 1]) + abs(a[x + 2] - b[x + 2])) / 3 * args.gain)
            row[x] = row[x + 1] = row[x + 2] = min(255, d)
        out.append(bytes(row))
    write_bmp(args.out, w, h, out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
