#!/usr/bin/env python3
"""Diff full c088c payloads between sweep versions to map commands to words.
Usage: sweep_diff.py [recfile]
Prints word-level diffs between consecutive distinct versions.
"""
import struct
import sys

path = sys.argv[1] if len(sys.argv) > 1 else '/mnt/d/x32/emulator/run4/rec_sweep2.txt'
MAGIC = 0xFEDCBA98
words = []
with open(path) as f:
    for ln in f:
        p = ln.split()
        if len(p) < 4 or int(p[1]) != 0:
            continue
        words.append((int(p[0]), int(p[2], 16)))
w = [x[1] for x in words]
hits = [i for i in range(len(w)-5)
        if w[i] == MAGIC and w[i+1:i+6] == [0x0009800C, 2, 0, 0, 0]]
start = hits[-1]+6
t0 = words[start][0]
copies = []
i = start
while i < len(w):
    if w[i] != MAGIC or i+2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1], w[i+2]
    read = not (hdr & (1 << 30))
    j = i+3+(1 if read else 0)
    if not read and (hdr & 0xFFFFF) == 0xc088c:
        copies.append(((words[i][0]-t0)/1e9, tuple(w[j:j+cnt])))
    i = j+cnt
print('c088c copies:', len(copies))


def ff(v):
    return struct.unpack('<f', struct.pack('<I', v))[0]


prev = None
for t, pl in copies:
    if pl != prev and prev is not None:
        print('--- change at t=%.1fs: %d words differ ---' % (t, sum(1 for a, b in zip(prev, pl) if a != b)))
        n = 0
        for k, (a, b) in enumerate(zip(prev, pl)):
            if a != b and n < 25:
                print('  +0x%03x: %08x(%10.4g) -> %08x(%10.4g)' % (k, a, ff(a), b, ff(b)))
                n += 1
    prev = pl
