#!/usr/bin/env python3
"""Decode rec_minimal: WR address set, per-table versions, e0e32/e0b45/e0d39 changes."""
import hashlib

path = '/mnt/d/x32/emulator/run4/rec_minimal.txt'
MAGIC = 0xFEDCBA98
words = []
with open(path) as f:
    for ln in f:
        p = ln.split()
        if len(p) < 4 or int(p[1]) != 0:
            continue
        words.append((int(p[0]), int(p[2], 16)))
w = [x[1] for x in words]
hits = [i for i in range(len(w) - 5)
        if w[i] == MAGIC and w[i+1:i+6] == [0x0009800C, 2, 0, 0, 0]]
print('verify landmarks: %d' % len(hits), flush=True)
start = hits[-1] + 6
t0 = words[start][0]

def h(pl):
    return hashlib.md5(str(tuple(pl)).encode()).hexdigest()[:8]

vers = {}
first_t = {}
i = start
while i < len(w):
    if w[i] != MAGIC or i + 2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1], w[i+2]
    write = bool(hdr & (1 << 30))
    j = i + 3 + (0 if write else 1)
    if write:
        a = hdr & 0xFFFFF
        t = (words[i][0] - t0) / 1e9
        x = h(w[j:j+cnt])
        if a not in vers:
            vers[a] = {}
            first_t[a] = t
        if x not in vers[a]:
            vers[a][x] = t
    i = j + cnt

print('WR addrs (%d):' % len(vers), flush=True)
for a in sorted(vers):
    ts = sorted(vers[a].values())
    print('  WR %05x: %d versions t=%s' % (a, len(ts), ['%.1f' % t for t in ts][:12]), flush=True)

# e0e32 head-word timeline
print('== e0e32 +0x00 timeline ==', flush=True)
i = start
prev = None
while i < len(w):
    if w[i] != MAGIC or i + 2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1], w[i+2]
    write = bool(hdr & (1 << 30))
    j = i + 3 + (0 if write else 1)
    if write and (hdr & 0xFFFFF) == 0xe0e32 and cnt >= 1:
        head = w[j]
        t = (words[i][0] - t0) / 1e9
        if head != prev:
            print('  t=%.1f +0x00=%05x' % (t, head), flush=True)
            prev = head
    i = j + cnt
print('done', flush=True)
