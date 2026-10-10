import struct, sys
f = sys.argv[1] if len(sys.argv) > 1 else '/mnt/d/x32/analysis/wt_99ccc.txt'
pcs = sys.argv[2].split(',') if len(sys.argv) > 2 else ['903b6']
rows = []
for ln in open(f):
    p = dict(x.split('=', 1) for x in ln.split() if '=' in x)
    if p.get('addr') != p.get('issued'): continue
    if p['pc'] not in pcs: continue
    v = int(p['new'], 16)
    fv = struct.unpack('<f', struct.pack('<I', v))[0]
    rows.append((int(p['step']), p['addr'], fv, v))
last_nz = max((r for r in rows if r[3]), default=None)
print('rows', len(rows), 'last nonzero', last_nz)
# magnitude envelope per 1e6 steps
buck = {}
for s, a, fv, v in rows:
    b = s // 2_000_000
    m = abs(fv) if fv == fv else float('inf')
    buck[b] = max(buck.get(b, 0.0), m)
for b in sorted(buck):
    print(f'{b*2_000_000/266e6:8.4f}s  max|x|={buck[b]:.4g}')
