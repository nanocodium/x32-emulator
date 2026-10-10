#!/usr/bin/env python3
"""Per output-converter group: source pointer and nonzero write count.
Usage: conv_groups.py tracefile
"""
import re, sys
cur_src = None
groups = []
nz = tot = 0
for ln in open(sys.argv[1]):
    m = re.match(r'T (\w+): \w+\s+(.*?)\s+I0-7:', ln)
    if not m: continue
    pc, txt = m.group(1), m.group(2)
    if pc == '090708':
        if cur_src is not None:
            groups.append((cur_src, tot, nz))
        mm = re.search(r'I14=(0x[0-9a-f]+)', ln)
        cur_src = mm.group(1) if mm else '?'
        tot = nz = 0
    elif pc == '090717':
        mm = re.search(r'R2=(0x[0-9a-f]+)', ln)
        if mm:
            tot += 1
            if mm.group(1) != '0x0':
                nz += 1
if cur_src is not None:
    groups.append((cur_src, tot, nz))
for g, t, n in groups:
    print('src=%s writes=%d nonzero=%d' % (g, t, n))
