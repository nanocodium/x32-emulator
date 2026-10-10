#!/usr/bin/env python3
"""Inspect factory .init prefs + librout for routing content."""
import os
import struct

P = '/mnt/d/x32/analysis/decrypted_413/prefs/'
for fn in sorted(os.listdir(P)):
    p = os.path.join(P, fn)
    d = open(p, 'rb').read()
    print('== %s (%d bytes): first 64: %s' % (fn, len(d), d[:64].hex()))
    # crude float scan: count plausible gain-ish floats
    nf = 0
    for i in range(0, len(d)-4, 4):
        v = struct.unpack_from('<f', d, i)[0]
        if 0.0 < abs(v) < 2.0:
            nf += 1
    print('   plausible-float32 count:', nf)
L = '/mnt/d/x32/analysis/decrypted_413/libs/'
for fn in ('librout', 'librout.idx'):
    p = os.path.join(L, fn)
    if os.path.exists(p):
        d = open(p, 'rb').read()
        print('== libs/%s (%d bytes): %s' % (fn, len(d), d[:128].hex()))
