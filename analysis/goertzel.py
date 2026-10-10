#!/usr/bin/env python3
"""Identify multitone slots in dumped buffers via exact-frequency projection.
Multitone: slot k -> 200*(k+1) Hz, amp 0.02. k=(n*2+ch)*8+slot.
Usage: goertzel.py dumpfile
"""
import math
import re
import sys

bufs = {}
cur = None
for ln in open(sys.argv[1]):
    m = re.match(r'\s*mem ([0-9a-f]+):', ln)
    if m:
        cur = m.group(1)
        bufs[cur] = []
        continue
    m = re.match(r'\s*[0-9a-f]+:([0-9a-f]{8})\s+(\S+)', ln)
    if m and cur:
        try:
            bufs[cur].append(float(m.group(2)))
        except ValueError:
            pass


def top(buf, n=6):
    N = len(buf)
    if N < 16:
        return [('short', 0)]
    res = []
    for k in range(128):
        f = 200.0*(k+1)
        w = 2.0*math.pi*f/48000.0
        sr = si = 0.0
        for i, v in enumerate(buf):
            sr += v*math.cos(w*i)
            si += v*math.sin(w*i)
        mag = math.hypot(sr, si)/N
        res.append((mag, k, f))
    res.sort(reverse=True)
    return [(k, f, m) for m, k, f in res[:n]]


for name, buf in bufs.items():
    print('== %s n=%d rms=%.5f' % (name, len(buf),
          math.sqrt(sum(v*v for v in buf)/len(buf)) if buf else 0))
    for k, f, m in top(buf):
        n2 = k//8
        print('   k=%-4d f=%-8.0f mag=%.5f -> rx_only %d,%s,%d' % (
            k, f, m, n2//2, 'B' if n2 % 2 else 'A', k % 8))
