#!/usr/bin/env python3
"""Diff e0e32-table versions in rec_sweep3 (source-select effects)."""
import struct

path = '/mnt/d/x32/emulator/run4/rec_sweep3.txt'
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
    if not read and (hdr & 0xFFFFF) == 0xe0e32:
        copies.append(((words[i][0]-t0)/1e9, tuple(w[j:j+cnt])))
    i = j+cnt
print('e0e32 copies:', len(copies))


def ff(v):
    return struct.unpack('<f', struct.pack('<I', v))[0]


prev = None
for t, pl in copies:
    if pl != prev and prev is not None:
        print('--- change at t=%.1fs: %d words differ ---' % (t, sum(1 for a, b in zip(prev, pl) if a != b)))
        n = 0
        for k, (a, b) in enumerate(zip(prev, pl)):
            if a != b and n < 30:
                print('  +0x%02x: %06x -> %06x' % (k, a, b))
                n += 1
    prev = pl
