#!/usr/bin/env python3
"""Dump /ch/01, /main, /outputs blocks from X32.init."""
txt = open('/mnt/d/x32/analysis/decrypted_413/prefs/X32.init',
           encoding='ascii', errors='replace').read().splitlines()


def block(start_pat, n):
    for i, ln in enumerate(txt):
        if ln.rstrip() == start_pat:
            for ln2 in txt[i:i+n]:
                print(ln2[:130])
            return


print('===== /ch/01 (40 lines) =====')
block('/ch/01', 40)
print('===== /main (14 lines) =====')
block('/main/st', 8)
block('/main/m', 8)
print('===== /outputs (40 lines) =====')
for i, ln in enumerate(txt):
    if ln.rstrip() == '/outputs':
        for ln2 in txt[i:i+40]:
            print(ln2[:130])
        break
