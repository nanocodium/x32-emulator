#!/usr/bin/env python3
"""Dump /outputs + /config/routing-ish + ch01 mix lines from X32.init."""
txt = open('/mnt/d/x32/analysis/decrypted_413/prefs/X32.init',
           encoding='ascii', errors='replace').read().splitlines()
for i, ln in enumerate(txt):
    if ln.rstrip() == '/outputs':
        print('===== /outputs =====')
        for ln2 in txt[i:i+40]:
            print(' ', ln2[:120])
        break
print('===== ch01 mix block =====')
for i, ln in enumerate(txt):
    if ln.startswith('mix ') and txt[max(0, i-14):i] and '/ch/01' in txt[max(0, i-14):i]:
        pass
# find mix line right after /ch/01..eq block: print lines 224-256
for ln in txt[224:258]:
    print(' ', ln[:120])
print('===== /config (routing-relevant) =====')
for ln in txt:
    s = ln.strip()
    if s.startswith('/config') and any(k in s for k in ('out', 'rout', 'aes', 'card', 'xlr', 'main', 'bus', 'src', 'patch', 'assign')):
        print(' ', s[:120])
