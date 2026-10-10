import re, sys
# Group DM(I7,...) stream reads by reading PC: first/last I7 address and count, in order.
f = sys.argv[1] if len(sys.argv) > 1 else '/mnt/d/x32/analysis/tr_all.txt'
rows = []
blk = 0
for ln in open(f):
    m = re.match(r'T (\w+): \w+\s+(.*?)\s+I0-7: (.*?) I8-15', ln)
    if not m: continue
    pc, txt, i07 = m.group(1), m.group(2), m.group(3).split()
    if 'set B7' in txt:
        blk += 1
        rows.append(('---- B7 set', pc, txt))
        continue
    if 'DM(I7' in txt:
        rows.append((pc, i07[7], txt[:60]))
# compress
out = []
for r in rows:
    if r[0].startswith('----'):
        out.append([r[0] + ' @' + r[1] + ' ' + r[2], None, None, 0, ''])
        continue
    pc, i7, t = r
    if out and out[-1][0] == pc:
        out[-1][2] = i7; out[-1][3] += 1
    else:
        out.append([pc, i7, i7, 1, t])
for o in out[:400]:
    print(o[0], o[1], o[2], o[3], o[4])
