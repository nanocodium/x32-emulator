#!/usr/bin/env python3
"""Values written by 090717 per group source. Usage: grp_vals.py tracefile"""
import re, sys, struct
cur_src = None
vals = {}
for ln in open(sys.argv[1]):
    m = re.match(r'T (\w+): \w+\s+(.*?)\s+I0-7:', ln)
    if not m: continue
    pc, txt = m.group(1), m.group(2)
    if pc == '090708':
        mm = re.search(r'I14=(0x[0-9a-f]+)', ln)
        cur_src = mm.group(1) if mm else '?'
    elif pc == '090717' and cur_src in ('0xc1834', '0x99e29'):
        mm = re.search(r'R2=(0x[0-9a-f]+)', ln)
        if mm:
            v = int(mm.group(1), 16)
            vals.setdefault(cur_src, []).append(v)
for s, vv in vals.items():
    fl = [struct.unpack('<f', struct.pack('<I', (x + 2**32) % 2**32))[0] if x > 0x7fffffff else x / 2**31 for x in vv[:8]]
    print(s, 'n=%d' % len(vv), 'first raw:', ['%08x' % ((x + 2**32) % 2**32) for x in vv[:8]])
