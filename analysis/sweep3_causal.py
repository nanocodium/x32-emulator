#!/usr/bin/env python3
"""Causal map: which ARM WRITE precedes each e0e32-readback change in rec_sweep3.
Tracks readback versions of e0e32 (DSP-owned) + version changes of all WRITES.
Prints e0e32 change times with candidate writes in [T-1.0s, T].
"""
import hashlib
import sys

path = '/mnt/d/x32/emulator/run4/rec_sweep3.txt'
MAGIC = 0xFEDCBA98
words = []
nmark = 0
with open(path) as f:
    for ln in f:
        p = ln.split()
        if not p:
            continue
        if p[0] == 'MARK':
            continue
        if len(p) < 4 or int(p[1]) != 0:
            continue
        words.append((int(p[0]), int(p[2], 16)))
w = [x[1] for x in words]
hits = [i for i in range(len(w) - 5)
        if w[i] == MAGIC and w[i+1:i+6] == [0x0009800C, 2, 0, 0, 0]]
start = hits[-1] + 6
t0 = words[start][0]

def h(pl):
    return hashlib.md5(str(tuple(pl)).encode()).hexdigest()[:8]

# pass 1: collect write versions + e0e32 readback timeline
writes = {}   # addr -> list of (t, hash)
rb = []       # (t, hash) for e0e32 reads
i = start
while i < len(w):
    if w[i] != MAGIC or i + 2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1], w[i+2]
    read = not (hdr & (1 << 30))
    j = i + 3 + (1 if read else 0)
    a = hdr & 0xFFFFF
    t = (words[i][0] - t0) / 1e9
    pl = w[j:j+cnt]
    if read and a == 0xe0e32 and len(pl) == cnt:
        rb.append((t, h(pl), tuple(pl[:4])))
    elif not read:
        writes.setdefault(a, []).append((t, h(pl)))
    i = j + cnt

print('e0e32 readbacks: %d, write addrs: %s' % (len(rb), sorted('WR %05x x%d' % (a, len(v)) for a, v in writes.items())), flush=True)

# distinct write versions with first-seen times
wvers = {}
for a, tl in writes.items():
    seen = {}
    for t, x in tl:
        if x not in seen:
            seen[x] = t
    wvers[a] = sorted((t, x) for x, t in seen.items())

# e0e32 readback changes
prev = None
for t, x, head in rb:
    if prev is not None and x != prev[1]:
        print('--- e0e32 readback change at t=%.2fs (head %s), prev t=%.2fs ---' % (
            t, ' '.join('%05x' % v for v in head), prev[0]), flush=True)
        for a in sorted(wvers):
            recent = [(tt, xx) for tt, xx in wvers[a] if tt <= t and tt > t - 1.0]
            if recent:
                print('    candidate WR %05x versions @%s' % (a, ','.join('%.2f' % tt for tt, _ in recent)), flush=True)
    prev = (t, x)
print('done', flush=True)
