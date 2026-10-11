#!/usr/bin/env python3
"""Distribution of I9 at 090310 (dest walk) + I8 slots."""
import re
import sys
from collections import Counter

ci9 = Counter()
slots = Counter()
for ln in open(sys.argv[1]):
    m = re.match(r'T 090310\: .*?I8-15: (\w+) (\w+)', ln)
    if not m:
        continue
    try:
        i8, i9 = int(m.group(1), 16), int(m.group(2), 16)
    except ValueError:
        continue
    ci9[i9] += 1
    if 0xb8000 <= i8 <= 0xb83ff:
        base = 0xb8000 if i8 < 0xb8200 else 0xb8200
        slots[(i8 - base) % 8] += 1
vals = sorted(ci9)
print('090310 count:', sum(ci9.values()))
print('I9 min/max/n:', '%05x' % vals[0], '%05x' % vals[-1], len(vals))
print('I9 first 20:', ['%05x' % v for v in vals[:20]])
print('I9 last 20:', ['%05x' % v for v in vals[-20:]])
print('I8 slots:', dict(slots))
# gaps?
gaps = [(vals[i+1]-vals[i], vals[i]) for i in range(len(vals)-1) if vals[i+1]-vals[i] > 8]
print('big gaps (>8):', [(hex(g), '%05x' % v) for g, v in gaps[:10]])
