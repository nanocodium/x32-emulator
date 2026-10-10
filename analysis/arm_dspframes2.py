#!/usr/bin/env python3
"""Dump full DSP frame descriptor table + find code refs to it."""
import struct

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000

print('--- descriptor rows (file 0x14b430, 4 words/row) ---')
for r in range(24):
    o = 0x14b430 + r*16
    a, b, c, d = struct.unpack_from('<IIII', data, o)
    print('  row%02d @0x%08x: addr=%05x cnt=%4d (%04x) f3=%08x f4=%08x' % (
        r, base+o, a & 0xFFFFF, b, b, c, d))

# find literal pools containing the table base or row addresses
print('--- pools referencing table area 0x8014b430-0x8014b520 ---')
for off in range(0, len(data)-4, 4):
    v = struct.unpack_from('<I', data, off)[0]
    if 0x8014b430 <= v <= 0x8014b520:
        print('  pool file 0x%x (arm 0x%08x) -> 0x%08x' % (off, base+off, v))
