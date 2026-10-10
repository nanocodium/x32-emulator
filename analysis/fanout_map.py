#!/usr/bin/env python3
"""Map RX slot -> dest buffer from fan-out trace (I8/I9 per inner iter).
Usage: fanout_map.py tracefile
RX SP0A base b8000 (ping) / b8200 (pong); slot = (addr-base) % 8.
Dest I9 (PM DAG2 idx1 -> printed as I9).
"""
import re
import sys

seen = {}
order = []
for ln in open(sys.argv[1]):
    m = re.match(r'T (09031[01])\: .*?I8-15: (\w+) (\w+)', ln)
    if not m:
        continue
    pc, i8s, i9s = m.group(1), m.group(2), m.group(3)
    try:
        i8, i9 = int(i8s, 16), int(i9s, 16)
    except ValueError:
        continue
    if 0xb8000 <= i8 <= 0xb83ff:
        base = 0xb8000 if i8 < 0xb8200 else 0xb8200
        slot = (i8 - base) % 8
        key = (slot, i9)
        if key not in seen:
            seen[key] = pc
            order.append(key)
print('total distinct (slot,dest):', len(order))
for slot, dest in order[:80]:
    print('rx slot %d -> PM %05x  (at %s)' % (slot, dest, seen[(slot, dest)]))
