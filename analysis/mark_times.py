#!/usr/bin/env python3
"""Absolute file-times of e0e32 changes in rec_sweep3 (for --mark-ms)."""
words = []
with open('/mnt/d/x32/emulator/run4/rec_sweep3.txt') as f:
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
print('t0_ns=%d t0_ms=%.3f firstrec_ms=%.3f' % (t0, t0 / 1e6, words[0][0] / 1e6), flush=True)
i = start
prev = None
while i < len(w):
    if w[i] != M or i + 2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1], w[i+2]
    write = bool(hdr & (1 << 30))
    j = i + 3 + (0 if write else 1)
    if write and (hdr & 0xFFFFF) == 0xe0e32:
        pl = tuple(w[j:j+cnt])
        if prev is not None and pl != prev:
            print('change at file_ms=%.3f head=%s' % (
                words[i][0] / 1e6, ' '.join('%05x' % v for v in pl[:3])), flush=True)
        prev = pl
    i = j + cnt
print('done', flush=True)
