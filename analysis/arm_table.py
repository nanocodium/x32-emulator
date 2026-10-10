#!/usr/bin/env python3
"""Locate the DSP channel-table template (99cdc/99152/...) in dcpapp.bin
and disassemble around the hits. Windows capstone python."""
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
print('bin size', len(data))
base = 0x80000000

for name, val in [('99cdc', 0x99cdc), ('99152', 0x99152), ('99ccc', 0x99ccc),
                  ('e0e32', 0xe0e32), ('c088c', 0xc088c)]:
    b = struct.pack('<I', val)
    offs = []
    o = 0
    while True:
        o = data.find(b, o)
        if o < 0:
            break
        offs.append(o)
        o += 4
    print(name, len(offs), ['0x%x' % x for x in offs[:10]])

# context dump around first 99cdc hit as words
o = data.find(struct.pack('<I', 0x99cdc))
print('--- words around 0x%x ---' % o)
for k in range(-8, 24):
    v = struct.unpack_from('<I', data, o + k*4)[0]
    print('  +0x%03x: %08x' % (k*4, v))
