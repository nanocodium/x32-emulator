#!/usr/bin/env python3
"""Parse X32.init factory config for routing-relevant nodes."""
import re
import sys

txt = open('/mnt/d/x32/analysis/decrypted_413/prefs/X32.init',
           encoding='ascii', errors='replace').read().splitlines()
print('lines:', len(txt))
print('--- head ---')
for ln in txt[:25]:
    print(' ', ln)
pats = sys.argv[1:] or ['mix/st', 'mix/on', 'mix/fader', 'rout', 'output',
                        'config/source', 'grp/', 'main/', 'bus/', 'dca',
                        'mute', 'mono', 'mlevel', 'send', '/ch/01/']
print('--- matches ---')
for i, ln in enumerate(txt):
    if any(p in ln for p in pats):
        print('%5d: %s' % (i, ln[:110]))
