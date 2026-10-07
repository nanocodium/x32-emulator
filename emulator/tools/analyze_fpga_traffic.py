#!/usr/bin/env python3
"""Summarize FPGA slave transfer log."""
import collections
import sys

path = sys.argv[1] if len(sys.argv) > 1 else r"D:\x32\emulator\run4\fpga_rt.log"
vals = []
for line in open(path, errors="replace"):
    line = line.strip()
    if line.startswith("FPGA in "):
        vals.append(int(line.split()[-1], 16))

print("transfers:", len(vals))
cnt = collections.Counter(vals)
print("top values:", [(f"{v:02x}", c) for v, c in cnt.most_common(12)])

# find the last non-zero transfer and print context
last_nz = max((i for i, v in enumerate(vals) if v), default=-1)
print("last non-zero at index", last_nz, f"of {len(vals)}")
if last_nz >= 0:
    lo = max(0, last_nz - 40)
    print("context around last non-zero:")
    print(" ".join(f"{v:02x}" for v in vals[lo:last_nz + 20]))

# sample the tail pattern
print("tail 200:", " ".join(f"{v:02x}" for v in vals[-200:]))
