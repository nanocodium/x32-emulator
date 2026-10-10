#!/usr/bin/env python3
"""Count distinct versions per frame in rec_sweep3 (tables vs params)."""
import hashlib

path = '/mnt/d/x32/emulator/run4/rec_sweep4.txt'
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
vers = {}
firstlast = {}
i = start
while i < len(w):
    if w[i] != MAGIC or i+2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1], w[i+2]
    read = not (hdr & (1 << 30))
    j = i+3+(1 if read else 0)
    if not read:
        a = hdr & 0xFFFFF
        h = hashlib.md5(str(tuple(w[j:j+cnt])).encode()).hexdigest()[:8]
        t = (words[i][0]-t0)/1e9
        if a not in vers:
            vers[a] = {}
        if h not in vers[a]:
            vers[a][h] = t
    i = j+cnt
for a in sorted(vers):
    ts = sorted(vers[a].values())
    print('WR %05x: %d versions, t=%s' % (a, len(ts), ['%.1f' % t for t in ts][:14]))
