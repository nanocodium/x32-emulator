"""Show the end of a CSPI1 recording, decoded into frames per CS."""
import sys
rows = [l.split() for l in open(sys.argv[1])]
n = int(sys.argv[2]) if len(sys.argv) > 2 else 60
print('total', len(rows))
for r in rows[-n:]:
    t, cs, w, rep = int(r[0]), r[1], r[2], r[3]
    print('%14.6f ms  cs%s  %s  reply %s' % (t / 1e6, cs, w, rep))
