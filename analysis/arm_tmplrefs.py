#!/usr/bin/env python3
"""Find literal pools referencing DSP table templates / frame table."""
import struct

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000

tmpl_starts = [0x33fa4, 0x34478, 0x34fa4, 0x353f4, 0x35c68, 0x361cc, 0x36ea8,
               0x34f7c, 0x35898, 0x367c0, 0x368c8, 0x36eb4]
want = set(base + o for o in tmpl_starts)
want.add(0x8014b438)   # frame descriptor table
want.add(0x8014b430)

print('--- pools holding template/table addresses ---')
for off in range(0, len(data)-4, 4):
    v = struct.unpack_from('<I', data, off)[0]
    if v in want:
        print('  pool file 0x%x (arm 0x%08x) -> 0x%08x' % (off, base+off, v))
