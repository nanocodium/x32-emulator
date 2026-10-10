#!/usr/bin/env python3
"""Collect WR copies of a param block across rec_fader.txt.
Usage: dump_params.py ADDR [NWORDS]  (e.g. dump_params.py c088c 12)
Shows first/middle/last copies + trajectory of each word.
"""
import sys, struct

path = '/mnt/d/x32/emulator/run4/rec_fader.txt'
want = int(sys.argv[1], 16)
NW = int(sys.argv[2]) if len(sys.argv) > 2 else 12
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
start = hits[-1] + 6
t0 = words[start][0]
copies = []
i = start
rw = w[start:]
ts = [t for t, _ in words[start:]]
while i < len(rw):
    if rw[i] != MAGIC or i + 2 >= len(rw):
        i += 1
        continue
    hdr, cnt = rw[i+1], rw[i+2]
    read = not (hdr & (1 << 30))
    j = i + 3 + (1 if read else 0)
    if not read and (hdr & 0xFFFFF) == want:
        copies.append((ts[i], rw[j:j+cnt]))
    i = j + cnt
print('copies of WR 0x%05x: %d' % (want, len(copies)))
def fmt(v):
    f = struct.unpack('<f', struct.pack('<I', v))[0]
    return '%08x(%10.4g)' % (v, f)
idx = [0, len(copies)//2, len(copies)-1]
for k in dict.fromkeys(idx):
    t, pl = copies[k]
    print('copy %d t=%.1fs:' % (k, (t-t0)/1e9),
          ' '.join(fmt(v) for v in pl[:NW]))
print('trajectories (first->last distinct):')
for o in range(min(NW, len(copies[0][1]))):
    seq = [c[1][o] for c in copies]
    if seq[0] != seq[-1]:
        f0 = struct.unpack('<f', struct.pack('<I', seq[0]))[0]
        f1 = struct.unpack('<f', struct.pack('<I', seq[-1]))[0]
        chg = next(k for k in range(len(seq)) if seq[k] != seq[0])
        print('  +0x%x: %08x(%.4g) -> %08x(%.4g) changes at copy %d/%d' % (
            o, seq[0], f0, seq[-1], f1, chg, len(seq)))
