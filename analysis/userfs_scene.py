#!/usr/bin/env python3
"""Parse userfs scene/snippet areas on sd_core.img.
Dir: scene a=0x63 b=0x20000; snippet a=0x63 b=0x20000 (same?).
Guess a=block index (1KB?), b=size bytes. Dump headers.
"""
import struct

d = open('/mnt/d/x32/emulator/run/sd_core.img', 'rb').read()
P2 = 0x04F00000


def dump(tag, a, b):
    # try a as byte offset within p2, b as size
    for base, desc in ((P2 + a*0x400, 'a*1KB'), (P2 + a, 'a*1B'),
                       (P2 + a*0x200, 'a*512B')):
        if base + 64 > len(d):
            continue
        chunk = d[base:base+64]
        print('%s base=%s(0x%x): %s' % (tag, desc, base, chunk.hex()))
        asc = ''.join(chr(c) if 32 <= c < 127 else '.' for c in chunk[:64])
        print('   ascii: %s' % asc)


dump('scene', 0x63, 0x20000)
# also scan p2 for .scn-ish magic / scene names
print('--- scan p2 for scene-like headers ---')
seg = d[P2:P2+0x100000]
for kw in (b'SCENE', b'Scene', b'show', b'SHOW', b'DCP SCENE', b'scn'):
    idxs = []
    o = 0
    while True:
        o = seg.find(kw, o)
        if o < 0 or len(idxs) > 8:
            break
        idxs.append(o)
        o += 1
    for o in idxs:
        print('  %r at p2+0x%x: %s' % (kw, o, seg[o:o+48].hex()))
