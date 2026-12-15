#!/usr/bin/env python3
"""OpenE87 photo converter: any picture -> "DWPH" blob for the round 360 px display.

The blob is byte-identical to what the iPhone app (ios/.../Core/PhotoBlob.swift) and the
firmware (firmware/core/dw_photo.c) use: 16-byte header + rows of in-circle RGB565 LE pixels.

  dwph.py encode photo.jpg out.dwph [--small] [--zoom 1.5] [--dx 0.1] [--dy -0.05] [--no-dither]
  dwph.py check out.dwph
  dwph.py preview out.dwph preview.bmp

Decoding: Pillow if installed, otherwise macOS `sips` converts to BMP (no extra packages).
This tool only writes files. It never talks to the watch.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

MAGIC = 0x48505744
HDR = 16
SLOT_SIZE = 0x32000
BAYER = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def x0(d, y):
    dy = 2 * y + 1 - d
    lim = d * d - dy * dy
    for x in range(d // 2):
        dx = 2 * x + 1 - d
        if dx * dx <= lim:
            return x
    return d // 2


def payload_len(d):
    return sum(2 * (d - 2 * x0(d, y)) for y in range(d))


def rgb565(r, g, b, x, y, dither):
    t = BAYER[y & 3][x & 3] if dither else 0
    return (min(31, (r + (t >> 1)) >> 3) << 11 | min(63, (g + (t >> 2)) >> 2) << 5
            | min(31, (b + (t >> 1)) >> 3))


def encode_rgb(pixels, d, dither=True):
    """pixels: function (x, y) -> (r, g, b) for a d x d image."""
    assert d in (360, 180)
    out = bytearray()
    for y in range(d):
        a = x0(d, y)
        for x in range(a, d - a):
            r, g, b = pixels(x, y)
            out += struct.pack("<H", rgb565(r, g, b, x, y, dither))
    hdr = struct.pack("<IBBHII", MAGIC, 1, 1 if d == 360 else 2, d, len(out), zlib.crc32(out))
    return bytes(hdr) + bytes(out)


def check(blob):
    """Returns None when the blob passes the firmware's checks, else the reason."""
    if len(blob) < HDR:
        return "too short"
    magic, ver, scale, d, plen, crc = struct.unpack_from("<IBBHII", blob)
    if magic != MAGIC or ver != 1:
        return "bad magic/version"
    if (scale, d) not in ((1, 360), (2, 180)):
        return "bad scale/diameter"
    if plen != payload_len(d) or HDR + plen > SLOT_SIZE or len(blob) != HDR + plen:
        return "bad length"
    if zlib.crc32(blob[HDR:]) != crc:
        return "bad CRC"
    return None


# --- picture loading ---------------------------------------------------------------

def read_bmp(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:2] != b"BM":
        raise ValueError("not a BMP")
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    comp = struct.unpack_from("<I", data, 30)[0]
    if bpp not in (24, 32) or comp not in (0, 3):
        raise ValueError("unsupported BMP %d bpp, compression %d" % (bpp, comp))
    flip = h > 0
    h = abs(h)
    step = bpp // 8
    stride = (w * step + 3) & ~3
    rows = []
    for y in range(h):
        sy = h - 1 - y if flip else y
        base = off + sy * stride
        row = data[base:base + w * step]
        rows.append([(row[i + 2], row[i + 1], row[i]) for i in range(0, w * step, step)])
    return w, h, rows


def load_picture(path):
    try:
        from PIL import Image, ImageOps  # optional
        im = ImageOps.exif_transpose(Image.open(path)).convert("RGB")
        w, h = im.size
        px = list(im.getdata())
        return w, h, [px[y * w:(y + 1) * w] for y in range(h)]
    except ImportError:
        pass
    if path.lower().endswith(".bmp"):
        return read_bmp(path)
    sips = shutil.which("sips")
    if not sips:
        raise SystemExit("Install Pillow (pip install pillow) or convert the picture to 24-bit BMP")
    with tempfile.TemporaryDirectory() as tmp:
        bmp = os.path.join(tmp, "in.bmp")
        # Downsample big photos first so the pure-Python path stays fast.
        subprocess.run([sips, "-s", "format", "bmp", "-Z", "1200", path, "--out", bmp],
                       check=True, capture_output=True)
        return read_bmp(bmp)


def crop(w, h, rows, d, zoom=1.0, dx=0.0, dy=0.0):
    """Same view as CropState in the app: zoom 1 = short side fills the circle,
    dx/dy = picture centre offset in circle diameters (screen coordinates)."""
    zoom = min(max(zoom, 1.0), 4.0)
    s = zoom * d / min(w, h)                 # picture px -> output px
    mx = max(0.0, (w * s / d - 1) / 2)
    my = max(0.0, (h * s / d - 1) / 2)
    dx = min(max(dx, -mx), mx)
    dy = min(max(dy, -my), my)
    left = (d - w * s) / 2 + dx * d
    top = (d - h * s) / 2 + dy * d
    inv = 1.0 / s
    n = max(1, int(inv + 0.999))             # box filter size in source pixels
    out = []
    for y in range(d):
        line = []
        sy0 = (y + 0.5 - top) * inv - n / 2
        for x in range(d):
            sx0 = (x + 0.5 - left) * inv - n / 2
            r = g = b = c = 0
            for j in range(n):
                yy = min(h - 1, max(0, int(sy0 + j + 0.5)))
                row = rows[yy]
                for i in range(n):
                    p = row[min(w - 1, max(0, int(sx0 + i + 0.5)))]
                    r += p[0]; g += p[1]; b += p[2]; c += 1
            line.append((r // c, g // c, b // c))
        out.append(line)
    return out


def write_bmp(path, d, pix):
    stride = (d * 3 + 3) & ~3
    body = bytearray()
    for y in range(d - 1, -1, -1):
        row = bytearray()
        for x in range(d):
            r, g, b = pix(x, y)
            row += bytes((b, g, r))
        body += row + b"\0" * (stride - len(row))
    hdr = struct.pack("<2sIHHI", b"BM", 54 + len(body), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, d, d, 1, 24, 0, len(body), 2835, 2835, 0, 0)
    with open(path, "wb") as f:
        f.write(hdr + info + body)


def decode(blob, bg=(0, 0, 0)):
    d = struct.unpack_from("<H", blob, 6)[0]
    img = [[bg] * d for _ in range(d)]
    p = HDR
    for y in range(d):
        a = x0(d, y)
        for x in range(a, d - a):
            v = blob[p] | blob[p + 1] << 8
            p += 2
            img[y][x] = ((v >> 11) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31)
    return d, img


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    e = sub.add_parser("encode")
    e.add_argument("src"); e.add_argument("dst")
    e.add_argument("--small", action="store_true", help="180 px, shown pixel-doubled (~51 KB)")
    e.add_argument("--zoom", type=float, default=1.0)
    e.add_argument("--dx", type=float, default=0.0)
    e.add_argument("--dy", type=float, default=0.0)
    e.add_argument("--no-dither", action="store_true")
    c = sub.add_parser("check"); c.add_argument("blob")
    p = sub.add_parser("preview"); p.add_argument("blob"); p.add_argument("bmp")
    a = ap.parse_args(argv)

    if a.cmd == "encode":
        d = 180 if a.small else 360
        w, h, rows = load_picture(a.src)
        img = crop(w, h, rows, d, a.zoom, a.dx, a.dy)
        blob = encode_rgb(lambda x, y: img[y][x], d, not a.no_dither)
        assert check(blob) is None
        with open(a.dst, "wb") as f:
            f.write(blob)
        print("%s: %d bytes, D=%d, crc32=%08x" % (a.dst, len(blob), d, zlib.crc32(blob[HDR:])))
    elif a.cmd == "check":
        blob = open(a.blob, "rb").read()
        why = check(blob)
        print("OK" if why is None else "INVALID: " + why)
        return 0 if why is None else 1
    else:
        blob = open(a.blob, "rb").read()
        if check(blob):
            raise SystemExit("invalid blob")
        d, img = decode(blob)
        write_bmp(a.bmp, d, lambda x, y: img[y][x])
        print(a.bmp)
    return 0


if __name__ == "__main__":
    sys.exit(main())
