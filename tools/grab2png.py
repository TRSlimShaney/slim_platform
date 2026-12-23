"""Convert the port's screen grabs (grabNNN.bmp, which Print Screen writes in the game folder) to
PNG, scaled up 2x (a larger image, such as the port's --shot at a higher --resolution, stays at
its size), so a run nobody watches can be looked at afterwards.

    python -I tools/grab2png.py build/game_hydro/grab*.bmp

Take grabs in an unattended run with run_port.py's --key: `-- --key 900:0x2C` presses Print
Screen at frame 900. The PNG goes next to each BMP.
"""
import struct
import sys
import zlib


def png(path, w, h, rows):
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    raw = b"".join(b"\0" + r for r in rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def convert(src, dst, scale=None):
    d = open(src, "rb").read()
    off = struct.unpack_from("<I", d, 10)[0]
    hsize, w, h, _, bpp, comp = struct.unpack_from("<IiiHHI", d, 14)
    if scale is None:
        scale = 2 if w <= 640 else 1  # the game's grabs doubled; --shot's larger ones as they are
    masks = None
    if comp == 3:
        masks = struct.unpack_from("<III", d, 14 + hsize) if hsize == 40 else struct.unpack_from("<III", d, 54)
    stride = (w * bpp // 8 + 3) & ~3
    rows = []
    for y in range(abs(h)):
        sy = abs(h) - 1 - y if h > 0 else y
        r = d[off + sy * stride: off + sy * stride + w * bpp // 8]
        out = bytearray()
        for x in range(w):
            if bpp == 16:
                v = r[2 * x] | r[2 * x + 1] << 8
                if masks and masks[1] == 0x7E0:
                    c = ((v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31)
                else:
                    c = ((v >> 10 & 31) * 255 // 31, (v >> 5 & 31) * 255 // 31, (v & 31) * 255 // 31)
            else:
                c = (r[3 * x + 2], r[3 * x + 1], r[3 * x])
            out += bytes(c) * scale
        rows += [bytes(out)] * scale
    png(dst, w * scale, abs(h) * scale, rows)
    print(dst, w, h, bpp, comp)


for src in sys.argv[1:]:
    convert(src, src[:-4] + ".png")
