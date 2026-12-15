#!/usr/bin/env python3
"""Section and RAM summary from an SDK build directory (segment_list.txt + sdk.map)."""
import re, sys
def report(d):
    seg = open(f"{d}/segment_list.txt").read()
    size = {m[1]: int(m[2], 16) for m in re.finditer(r"^\s*\d+ (\S+)\s+([0-9a-f]{8}) ", seg, re.M)}
    mp = open(f"{d}/sdk.map", errors="replace").read()
    sym = lambda n: int(re.search(r"0x([0-9a-f]+)\s+" + n + r" = ", mp)[1], 16)
    heap = sym("_HEAP_END") - sym("_HEAP_BEGIN")
    ram0 = sym("RAM0_SIZE")
    return {".text": size.get(".text", 0), ".bss": size.get(".bss", 0), ".data": size.get(".data", 0),
            ".data_code": size.get(".data_code", 0), "RAM0": ram0, "heap": heap}
rows = [(d, report(d)) for d in sys.argv[1:]]
keys = list(rows[0][1])
print("| build | " + " | ".join(keys) + " |")
print("|---|" + "---:|" * len(keys))
for d, r in rows:
    print(f"| {d} | " + " | ".join(f"{r[k]:,}" for k in keys) + " |")
