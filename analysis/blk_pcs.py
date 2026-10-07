import re, collections, sys
pcs = collections.Counter()
for line in open('/mnt/d/x32/analysis/blk.txt'):
    m = re.match(r'  ([0-9a-f]{6}):', line)
    if m:
        pcs[m.group(1)] += 1
lo, hi = sys.argv[1], sys.argv[2]
sel = sorted(p for p in pcs if lo <= p <= hi)
print(len(sel))
print(' '.join('%s(%d)' % (p, pcs[p]) for p in sel))
