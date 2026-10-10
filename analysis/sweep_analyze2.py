#!/usr/bin/env python3
"""List versions over time of key frames in rec_sweep2.txt."""
import hashlib

path = '/mnt/d/x32/emulator/run4/rec_sweep2.txt'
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
print('handshakes:', hits)
start = hits[-1]+6 if hits else 0
t0 = words[start][0] if start < len(words) else 0
WANT = (0xc088c, 0xc0080, 0xe0aa2, 0xe0d39, 0xe0e32, 0xe0b45, 0xe0000)
vers = {}
i = start
while i < len(w):
    if w[i] != MAGIC or i+2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1], w[i+2]
    read = not (hdr & (1 << 30))
    j = i+3+(1 if read else 0)
    if not read and (hdr & 0xFFFFF) in WANT:
        pl = tuple(w[j:j+cnt])
        h = hashlib.md5(str(pl).encode()).hexdigest()[:8]
        vers.setdefault(hdr & 0xFFFFF, []).append(((words[i][0]-t0)/1e9, h, pl[:6]))
    i = j+cnt
for addr in sorted(vers):
    print('=== WR %05x: %d copies ===' % (addr, len(vers[addr])))
    last = None
    for t, h, head in vers[addr]:
        if h != last:
            print('  t=%7.1fs NEW %s [%s]' % (t, h, ' '.join('%08x' % v for v in head)))
            last = h
