#!/usr/bin/env python3
"""Which CS carries the small-control frames (c0f62 etc.)? Count hdr hits per cs."""
from collections import Counter

path = '/mnt/d/x32/emulator/run4/rec_minimal.txt'
want = {0x400c0f62: 'c0f62', 0x400c0f73: 'c0f73', 0x400c03f0: 'c03f0',
        0x400e0e32: 'e0e32', 0x400c088c: 'c088c'}
cnt = Counter()
n = 0
with open(path) as f:
    for ln in f:
        p = ln.split()
        if len(p) < 4:
            continue
        try:
            cs, w = int(p[1]), int(p[2], 16)
        except ValueError:
            continue
        n += 1
        if w in want:
            cnt[(want[w], cs)] += 1
print('lines=%d' % n, flush=True)
for k in sorted(cnt):
    print('  %s cs%s: %d' % (k[0], k[1], cnt[k]), flush=True)
# cs distribution overall
css = Counter()
with open(path) as f:
    for ln in f:
        p = ln.split()
        if len(p) < 4:
            continue
        try:
            css[int(p[1])] += 1
        except ValueError:
            pass
print('cs distribution: %s' % dict(css), flush=True)
print('done', flush=True)
