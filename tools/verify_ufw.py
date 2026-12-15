#!/usr/bin/env python3
"""Independent check of a lab UFW built with ufw-repack/swap_app.py.
  1. decrypt it with the research parser and extract app.bin -> must equal our build
     (+0xFF padding up to the slot size);
  2. recompute the JLFS data CRC (jl_crc16 = CRC-16/XMODEM) of every app-area entry;
  3. compare the decrypted flash.bin with the base UFW: only the app.bin data and the
     CRC/hcrc fields of app.bin and app_area_head may differ;
  4. print SHA-256.
Usage: PYTHONPATH=<ufw-repack dir> verify_ufw.py <lab.ufw> <app.bin> <base.ufw>"""
import hashlib, sys
from pathlib import Path
from repack_ufw import parse_ufw, jl_crc16

lab_b, app, base_b = (Path(p).read_bytes() for p in sys.argv[1:4])
L, B = parse_ufw(lab_b), parse_ufw(base_b)
slot = next(e for e in L.jlfs_app_dir if e.name == "app.bin")
data = L.flash_bin_plain[slot.data_offset:slot.data_offset + slot.data_size]
ok_app = data[:len(app)] == app and set(data[len(app):]) <= {0xFF}
print(f"chipkey 0x{L.chipkey:04x} (base 0x{B.chipkey:04x})  app slot {slot.data_size} B, used {len(app)} B")
print(f"[1] app.bin inside UFW == build app.bin + 0xFF pad: {ok_app}")
bad = 0
for e in L.jlfs_app_dir:
    if e.data_crc == 0xFFFF or e.data_size in (0, 0xFFFFFFFF):
        continue
    c = jl_crc16(L.flash_bin_plain[e.data_offset:e.data_offset + e.data_size])
    bad += c != e.data_crc
    print(f"[2] JLFS {e.name:16s} stored 0x{e.data_crc:04x} computed 0x{c:04x} {'ok' if c == e.data_crc else 'MISMATCH'}")
allowed = set(range(slot.data_offset, slot.data_offset + slot.data_size))
for e in L.jlfs_app_dir:
    if e.name in ("app.bin", "app_area_head"):
        allowed |= set(range(e.hdr_off, e.hdr_off + 4))  # hcrc + data_crc
a, b = L.flash_bin_plain, B.flash_bin_plain
diff = [i for i in range(min(len(a), len(b))) if a[i] != b[i] and i not in allowed]
same_len = len(a) == len(b) and L.numents == B.numents
print(f"[3] bytes changed outside app.bin + its CRC fields: {len(diff)}; same geometry: {same_len}")
print("[4] sha256", hashlib.sha256(lab_b).hexdigest())
sys.exit(0 if ok_app and not bad and not diff and same_len else 1)
