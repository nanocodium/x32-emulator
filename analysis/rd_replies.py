#!/usr/bin/env python3
"""Decode DSP replies to ARM meter reads (RD e1d45/e1c65) in a rec file.
Rec format: t_ns cs word reply. For reads, DSP replies with memory content.
Usage: rd_replies.py recfile [maxframes]
"""
import struct
import sys

path = sys.argv[1]
MAXF = int(sys.argv[2]) if len(sys.argv) > 2 else 3
MAGIC = 0xFEDCBA98
rows = []
with open(path) as f:
    for ln in f:
        p = ln.split()
        if len(p) < 4 or int(p[1]) != 0:
            continue
        rows.append((int(p[0]), int(p[2], 16), int(p[3], 16)))
w = [(x[1], x[2]) for x in rows]
hits = [i for i in range(len(w)-5)
        if w[i][0] == MAGIC and [x[0] for x in w[i+1:i+6]] == [0x0009800C, 2, 0, 0, 0]]
start = hits[-1]+6
i = start
shown = 0
while i < len(w) and shown < MAXF*2:
    if w[i][0] != MAGIC or i+2 >= len(w):
        i += 1
        continue
    hdr, cnt = w[i+1][0], w[i+2][0]
    read = not (hdr & (1 << 30))
    j = i+3+(1 if read else 0)
    if read and (hdr & 0xFFFFF) in (0xe1d45, 0xe1c65):
        reps = [r for _, r in w[j:j+cnt]]
        nz = [(k, v) for k, v in enumerate(reps) if v != 0]
        floats = []
        for k, v in nz[:12]:
            f = struct.unpack('<f', struct.pack('<I', v))[0]
            floats.append('%d:%08x(%g)' % (k, v, f))
        print('RD %05x x%d t=%.1fs: %d/%d nonzero replies: %s' % (
            hdr & 0xFFFFF, cnt, (rows[i][0]-rows[start][0])/1e9,
            len(nz), len(reps), ' '.join(floats)))
        shown += 1
    i = j+cnt
