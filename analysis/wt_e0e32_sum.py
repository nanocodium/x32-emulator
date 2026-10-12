#!/usr/bin/env python3
"""Summarize wt_e0e32_run: writers by src, runtime C-writes, P-writes at flips."""
import re
from collections import Counter

path = '/mnt/d/x32/analysis/wt_e0e32_run.txt'
core_writes = []   # (t, pc, addr, old, new)
spi_writes = []    # (t, addr, old, new)
srcs = Counter()
n = 0
with open(path) as f:
    for ln in f:
        if ln.startswith('WT'):
            n += 1
            m = re.match(r'WT step=\d+ t~([\d.]+)s src=(\w) pc=([0-9a-f]+) issued=([0-9a-f]+) view=\w addr=([0-9a-f]+) old=([0-9a-f]+) new=([0-9a-f]+)', ln)
            if not m:
                print('UNPARSED: ' + ln.strip(), flush=True)
                continue
            t, src, pc, issued, addr, old, new = float(m.group(1)), m.group(2), m.group(3), m.group(4), m.group(5), m.group(6), m.group(7)
            srcs[src] += 1
            if src == 'C':
                core_writes.append((t, pc, addr, old, new))
            elif src == 'P':
                spi_writes.append((t, addr, old, new))
print('total WT=%d srcs=%s' % (n, dict(srcs)), flush=True)
print('== core-write PCs ==', flush=True)
for k, v in Counter((pc) for _, pc, _, _, _ in core_writes).most_common(10):
    print('  pc=%s x%d' % (k, v), flush=True)
late = [(t, pc, a, o, w) for t, pc, a, o, w in core_writes if t > 0.5]
print('core writes with t>0.5s: %d' % len(late), flush=True)
for t, pc, a, o, w in late[:40]:
    print('  t=%.3f pc=%s %s %s->%s' % (t, pc, a, o, w), flush=True)
print('== SPI writes to e0e32/e0e33 (t, addr, old->new) ==', flush=True)
for t, a, o, w in spi_writes:
    if a in ('e0e32', 'e0e33'):
        print('  t=%.3f %s %s->%s' % (t, a, o, w), flush=True)
print('== SPI writes to other addrs (count by addr) ==', flush=True)
for k, v in Counter(a for _, a, _, _ in spi_writes if a not in ('e0e32', 'e0e33')).most_common(20):
    print('  %s x%d' % (k, v), flush=True)
print('done', flush=True)
