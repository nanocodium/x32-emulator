import sys
# Compress the event sequence on one address into runs of (kind, pc, nonzero?)
import os
f = os.environ.get('F', '/mnt/d/x32/analysis/rw_ccc.txt')
addr = sys.argv[1] if len(sys.argv) > 1 else '99ccc'
lo = int(sys.argv[2]) if len(sys.argv) > 2 else 0
ev = []
for ln in open(f):
    if f'addr={addr} ' not in ln + ' ': continue
    p = dict(x.split('=', 1) for x in ln.split() if '=' in x)
    st = int(p['step'])
    if st < lo: continue
    if ln.startswith('RD'):
        ev.append((st, 'R', p['pc'], p['val']))
    elif p['issued'] == addr:
        ev.append((st, 'W', p['pc'], p['new']))
runs = []
for st, k, pc, v in ev:
    nz = v != '0'
    key = (k, pc)
    if runs and runs[-1][0] == key:
        r = runs[-1]; r[2] += 1; r[3] += nz; r[4] = v
    else:
        runs.append([key, st, 1, int(nz), v])
for (k, pc), st, n, nz, v in runs[:80]:
    print(f'{st:>11} {k} pc={pc} x{n:<5} nonzero={nz:<5} last={v}')
