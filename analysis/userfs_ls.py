#!/usr/bin/env python3
"""List userfs dir blob on sd_core.img p2 @0x4F00000 + scan for filenames."""
import re
import struct
import sys

img = sys.argv[1] if len(sys.argv) > 1 else '/mnt/d/x32/emulator/run/sd_core.img'
d = open(img, 'rb').read()
off = 0x04F00000
blob = d[off:off + 0x400]
magic = blob[0:0x30].split(b'\x00')[0]
print('magic', magic)
u30, u34, u38, u3c = struct.unpack_from('<IIII', blob, 0x30)
print('hdr +0x30=%d +0x34=%d +0x38=%#x +0x3c=%#x' % (u30, u34, u38, u3c))
for i in range(12):
    base = 0x40 + i*0x40
    e = blob[base:base+0x40]
    name = e[0:0x30].split(b'\x00')[0]
    if not name:
        break
    h0, h1, u32a, u32b = struct.unpack_from('<HHII', e, 0x30)
    print('entry %2d: %r h0=%#06x h1=%#06x a=%#010x b=%#010x' % (
        i, name.decode('ascii', 'replace'), h0, h1, u32a, u32b))
# scan p2 for scene/show-like names + .scn/.shw/.ini/.rou
print('--- name scan in p2 (first 8MB) ---')
seg = d[off:off+0x800000]
for m in set(re.findall(rb'[A-Za-z0-9_.-]{3,40}\.(?:scn|shw|ini|rou|snip|prj|lib|cfg|dat|bin)', seg)):
    print(' ', m)
print('--- scn/show mentions ---')
for m in set(re.findall(rb'(?i)(?:scene|show)[a-z0-9 _.-]{0,30}', seg)):
    print(' ', m[:60])
