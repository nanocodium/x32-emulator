#!/usr/bin/env python3
"""Find I9-source (09030c) when dest (090310) is 99252/99253 (M9 unknown).
Prints (I9 at 09030c, R1 stored, I8 slot) around 090310 with I9~9925x.
Usage: i9src.py tracefile
"""
import re
import sys

lines = [ln.rstrip() for ln in open(sys.argv[1]) if ln.startswith('T 09030')]
for i, ln in enumerate(lines):
    m = re.match(r'T (09030[cb]): .*?I8-15: (\w+) (\w+)', ln)
    if not m:
        continue
    pc, i8s, i9s = m.group(1), m.group(2), m.group(3)
    try:
        i9 = int(i9s, 16)
    except ValueError:
        continue
    if pc == '090310' and 0x9924e <= i9 <= 0x99262:
        print('--- 090310 I9=%05x (dest~%05x)' % (i9, i9))
        for ln2 in lines[max(0, i-4):i+1]:
            m2 = re.match(r'T (09030\w): .*?I8-15: (\w+) (\w+).*R: (\w+) (\w+)', ln2)
            if m2:
                print('   %s I8=%s I9=%s R0=%s R1=%s' % (
                    m2.group(1), m2.group(2), m2.group(3),
                    m2.group(4), m2.group(5)))
        break
