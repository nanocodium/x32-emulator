#!/usr/bin/env python3
"""Track F2/R2 producers/consumers in tr_gain.txt audio iteration (I9=c0e5x)."""
import re, sys
for ln in open(sys.argv[1]):
    m = re.match(r'T (\w+): (\w+)\s+(.*?)\s+I0-7: (.*?) I8-15: (.*?) R: (.*)$', ln.rstrip())
    if not m: continue
    pc, _, txt, i07, i815, r = m.groups()
    i9 = i815.split()[1] if len(i815.split()) > 1 else '?'
    # audio iteration: I9 in c0e54..c0e6f
    if not (i9.startswith('c0e5') or i9.startswith('c0e6')): continue
    if pc in ('090376','090377','090378','090379','09037a','090385','090386','090387','090388','090389','09038a','09038b','09038c','09038d'):
        rr = r.split()
        print(pc, 'I9='+i9, 'R2='+rr[2], 'F:', txt.split('|')[-1].strip()[:52])
