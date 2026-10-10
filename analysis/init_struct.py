#!/usr/bin/env python3
"""Structure of X32.init: line prefixes + ch/main sections."""
import re
from collections import Counter

txt = open('/mnt/d/x32/analysis/decrypted_413/prefs/X32.init',
           encoding='ascii', errors='replace').read().splitlines()
c = Counter()
for ln in txt:
    m = re.match(r'(/?[A-Za-z0-9_.-]+)', ln)
    c[m.group(1) if m else '?'] += 1
for k, v in c.most_common(60):
    print('%5d %s' % (v, k))
print('--- ch lines ---')
for i, ln in enumerate(txt):
    if ln.startswith('/ch/'):
        print(i, ln[:120])
        if i > 0 and sum(1 for _ in [0]) and len([l for l in txt[:i] if l.startswith('/ch/')]) > 14:
            break
