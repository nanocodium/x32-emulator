#!/usr/bin/env python3
"""(I8 slot, R1 content) for 090310 stores to dest 99252-9925c."""
import re
import sys

for ln in open(sys.argv[1]):
    m = re.match(r'T 090310\: .*?I8-15: (\w+) (\w+).*R: (\w+) (\w+)', ln)
    if not m:
        continue
    try:
        i8, i9 = int(m.group(1), 16), int(m.group(2), 16)
    except ValueError:
        continue
    if 0x99252 <= i9 <= 0x9925c:
        slot = '?'
        if 0xb8000 <= i8 <= 0xb83ff:
            base = 0xb8000 if i8 < 0xb8200 else 0xb8200
            slot = (i8 - base) % 8
        print('dest I9=%05x from RXslot=%s R0=%s R1(stored)=%s' % (
            i9, slot, m.group(3), m.group(4)))
