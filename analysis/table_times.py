#!/usr/bin/env python3
"""Timestamps of table-frame (WR e0xx) vs param-frame (WR c088c) copies."""
import sys

path = sys.argv[1] if len(sys.argv) > 1 else '/mnt/d/x32/emulator/run4/rec_routed.txt'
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
times = {}
i = start
while i < len(w):
    if w[i] != MAGIC or i+2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1], w[i+2]
    read = not (hdr & (1 << 30))
    j = i+3+(1 if read else 0)
    if not read:
        addr = hdr & 0xFFFFF
        key = 'table' if 0xe0a00 <= addr <= 0xf0000 else ('param' if addr in (0xc088c, 0xc0080) else 'other')
        times.setdefault(key, []).append((words[i][0]-t0)/1e9)
    i = j+cnt
for k, ts in times.items():
    print('%s: n=%d first=%.1f last=%.1f' % (k, len(ts), ts[0], ts[-1]))
    if k == 'table':
        print('   last 10:', ['%.1f' % t for t in ts[-10:]])
