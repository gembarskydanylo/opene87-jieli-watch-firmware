#!/usr/bin/env python3
"""Checks tools/dwph.py against the blobs the iPhone core produced (ios/tests/run.sh gen)
and against the firmware geometry constants. Run after ios/tests/run.sh."""
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dwph  # noqa: E402

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
gen = os.path.join(root, "build", "host", "ios")
fails = 0


def ok(c, what):
    global fails
    if not c:
        fails += 1
        print("FAIL", what)


ok(dwph.payload_len(360) == 203560 and dwph.payload_len(180) == 50896, "payload lengths")
# Same gradients as ios/tests/main.swift "gen": byte-identical blobs from Swift and Python.
b360 = dwph.encode_rgb(lambda x, y: (x & 255, y & 255, (x + y) & 255), 360, dither=False)
b180 = dwph.encode_rgb(lambda x, y: (x, 0, y), 180, dither=False)
ok(b360 == open(os.path.join(gen, "blob360.bin"), "rb").read(), "360 blob == Swift")
ok(b180 == open(os.path.join(gen, "blob180.bin"), "rb").read(), "180 blob == Swift")
bd = dwph.encode_rgb(lambda x, y: (x & 255, y & 255, (x + y) & 255), 360, dither=True)
ok(bd == open(os.path.join(gen, "blob360d.bin"), "rb").read(), "dithered blob == Swift")
ok(dwph.check(b360) is None and dwph.check(b180) is None, "check accepts")
bad = bytearray(b180); bad[200] ^= 1
ok(dwph.check(bytes(bad)) == "bad CRC", "check rejects corrupt")

# End to end through the CLI with a BMP written by the tool itself (no Pillow needed).
with tempfile.TemporaryDirectory() as t:
    src = os.path.join(t, "src.bmp")
    dwph.write_bmp(src, 180, lambda x, y: (255, 0, 0) if x < 90 else (0, 0, 255))
    out = os.path.join(t, "o.dwph")
    subprocess.run([sys.executable, os.path.join(root, "tools", "dwph.py"), "encode", src, out, "--small"],
                   check=True, capture_output=True)
    blob = open(out, "rb").read()
    ok(dwph.check(blob) is None, "cli blob valid")
    d, img = dwph.decode(blob)
    ok(img[90][20][0] > 240 and img[90][160][2] > 240, "cli crop colours")
    prev = os.path.join(t, "p.bmp")
    subprocess.run([sys.executable, os.path.join(root, "tools", "dwph.py"), "preview", out, prev], check=True,
                   capture_output=True)
    w, h, rows = dwph.read_bmp(prev)
    ok(w == 180 and rows[90][20][0] > 240, "preview bmp")

print("ALL DWPH TESTS PASS" if not fails else "%d DWPH TESTS FAILED" % fails)
sys.exit(1 if fails else 0)
