#!/usr/bin/env python3
"""Absolute t_ns of boot handshake + span of a rec file."""
import sys

path = sys.argv[1]
MAGIC = 0xFEDCBA98
first = last = n = 0
prev = []
with open(path) as f:
    for ln in f:
        p = ln.split()
        if len(p) < 4 or int(p[1]) != 0:
            continue
        t, wd = int(p[0]), int(p[2], 16)
        if not n:
            first = t
        last = t
        n += 1
        prev.append((t, wd))
        if len(prev) > 6:
            prev.pop(0)
        if len(prev) == 6 and prev[0][1] == MAGIC and \
           [x[1] for x in prev[1:]] == [0x0009800C, 2, 0, 0, 0]:
            print('handshake abs t_ns=%d (%.3f ms)' % (prev[0][0], prev[0][0]/1e6))
print('lines=%d first=%.3fms last=%.3fms' % (n, first/1e6, last/1e6))
