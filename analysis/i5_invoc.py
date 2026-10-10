#!/usr/bin/env python3
"""I5 (gain ptr) per 09038d within each 09036f invocation. Also I9/I14."""
import re
import sys

inv = -1
rows = []
for ln in open(sys.argv[1]):
    m = re.match(r'T (09036f|09038d): .*?I0-7: (.*?) I8-15: (.*?)( R:|$)', ln)
    if not m:
        continue
    pc = m.group(1)
    i07 = m.group(2).split()
    i815 = m.group(3).split()
    if pc == '09036f':
        inv += 1
        continue
    if inv < 0 or inv > 2:
        continue
    # I5 = i07[5], I9 = i815[1], I14 = i815[6]
    rows.append((inv, i07[5] if len(i07) > 5 else '?',
                 i815[1] if len(i815) > 1 else '?',
                 i815[6] if len(i815) > 6 else '?'))
for inv in range(3):
    r = [x[1:] for x in rows if x[0] == inv]
    i5 = sorted(set(x[0] for x in r))
    print('invoc %d: n09038d=%d I5=%s' % (inv, len(r), i5[:6]))
    print('   I9 :', sorted(set(x[1] for x in r))[:8])
    print('   I14:', sorted(set(x[2] for x in r))[:8])
