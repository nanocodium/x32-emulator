#!/usr/bin/env python3
"""Diff ARM table/param frames (last copies) between two rec files.
Usage: diff_tables.py recA recB
"""
import sys


def frames(path, cs=0):
    MAGIC = 0xFEDCBA98
    words = []
    with open(path) as f:
        for ln in f:
            p = ln.split()
            if len(p) < 4 or int(p[1]) != cs:
                continue
            words.append((int(p[0]), int(p[2], 16)))
    w = [x[1] for x in words]
    hits = [i for i in range(len(w)-5)
            if w[i] == MAGIC and w[i+1:i+6] == [0x0009800C, 2, 0, 0, 0]]
    start = hits[-1]+6
    out = {}
    i = start
    while i < len(w):
        if w[i] != MAGIC or i+2 >= len(w):
            i += 1
            continue
        hdr, cnt = w[i+1], w[i+2]
        read = not (hdr & (1 << 30))
        j = i+3+(1 if read else 0)
        if not read:
            out[hdr & 0xFFFFF] = w[j:j+cnt]
        i = j+cnt
    return out


a = frames(sys.argv[1])
b = frames(sys.argv[2])
print('frames: A=%d B=%d' % (len(a), len(b)))
for addr in sorted(set(a) | set(b)):
    pa, pb = a.get(addr), b.get(addr)
    if pa is None:
        print('  %05x only in B (x%d)' % (addr, len(pb)))
    elif pb is None:
        print('  %05x only in A (x%d)' % (addr, len(pa)))
    elif pa != pb:
        nd = sum(1 for x, y in zip(pa, pb) if x != y)
        print('  %05x DIFFERS: len %d/%d, %d words differ' % (addr, len(pa), len(pb), nd))
        for k, (x, y) in enumerate(zip(pa, pb)):
            if x != y and k < 12:
                print('    +0x%x: %08x -> %08x' % (k, x, y))
    else:
        print('  %05x identical (x%d)' % (addr, len(pa)))
