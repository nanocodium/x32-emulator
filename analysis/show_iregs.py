#!/usr/bin/env python3
"""Extract I0-I15 (+R) per PC from a --trace-range capture file."""
import re, sys
regs = {}
order = []
for ln in open(sys.argv[1]):
    m = re.match(r'T (\w+): .*?I0-7: (.*?) I8-15: (.*?)( R: (.*))?$', ln.rstrip())
    if not m: continue
    pc = m.group(1)
    i07 = m.group(2).split() + m.group(3).split()
    if len(i07) < 16: continue
    if pc not in regs:
        regs[pc] = []
        order.append(pc)
    regs[pc].append(i07)
want = sys.argv[2].split(',') if len(sys.argv) > 2 else None
for pc in order:
    if want and pc not in want: continue
    first, last = regs[pc][0], regs[pc][-1]
    mark = '  <-- CHANGED' if first != last else ''
    print(pc, 'I0-7:', ' '.join(first[:8]), 'I8-15:', ' '.join(first[8:16]), mark)
    if first != last:
        print(pc, 'last I0-7:', ' '.join(last[:8]), 'last I8-15:', ' '.join(last[8:16]))
