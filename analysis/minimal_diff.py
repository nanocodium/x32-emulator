#!/usr/bin/env python3
"""Word-diffs between versions for e0d39/e0000/b9ae9/e0e32 + t0_ms for replay."""
words = []
with open('/mnt/d/x32/emulator/run4/rec_minimal.txt') as f:
    for ln in f:
        p = ln.split()
        if len(p) < 4 or int(p[1]) != 0:
            continue
        words.append((int(p[0]), int(p[2], 16)))
w = [x[1] for x in words]
M = 0xFEDCBA98
hits = [i for i in range(len(w) - 5)
        if w[i] == M and w[i+1:i+6] == [0x9800C, 2, 0, 0, 0]]
start = hits[-1] + 6
t0 = words[start][0]
print('t0_ms=%.3f' % (t0 / 1e6), flush=True)

copies = {}
i = start
while i < len(w):
    if w[i] != M or i + 2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1], w[i+2]
    write = bool(hdr & (1 << 30))
    j = i + 3 + (0 if write else 1)
    if write and (hdr & 0xFFFFF) in (0xe0d39, 0xe0000, 0xb9ae9, 0xe0e32):
        a = hdr & 0xFFFFF
        t = (words[i][0] - t0) / 1e9
        copies.setdefault(a, []).append((t, tuple(w[j:j+cnt])))
    i = j + cnt

for a in (0xe0d39, 0xe0000, 0xb9ae9, 0xe0e32):
    tl = copies.get(a, [])
    print('== %05x: %d copies ==' % (a, len(tl)), flush=True)
    # collapse to distinct versions
    vers = []
    for t, pl in tl:
        if not vers or pl != vers[-1][1]:
            vers.append((t, pl))
    for k in range(1, len(vers)):
        t, pl = vers[k][0], vers[k][1]
        prev = vers[k-1][1]
        nd = sum(1 for x, y in zip(prev, pl) if x != y)
        print('  v%d->v%d at t=%.1f: %d words differ' % (k-1, k, t, nd), flush=True)
        n = 0
        for idx, (x, y) in enumerate(zip(prev, pl)):
            if x != y and n < 25:
                print('    +0x%03x: %06x -> %06x' % (idx, x, y), flush=True)
                n += 1
print('done', flush=True)
