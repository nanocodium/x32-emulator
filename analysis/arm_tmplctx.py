#!/usr/bin/env python3
"""Dump word-context around every 99cdc/99152/99ccc hit in dcpapp.bin."""
import struct

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000

for name, val in [('99cdc', 0x99cdc), ('99152', 0x99152), ('99ccc', 0x99ccc)]:
    b = struct.pack('<I', val)
    print('===== %s =====' % name)
    o = 0
    while True:
        o = data.find(b, o)
        if o < 0:
            break
        row = struct.unpack_from('<8I', data, max(0, o-16))
        print('file 0x%x (arm 0x%08x): %s' % (
            o, base+o, ' '.join('%08x' % v for v in row)))
        o += 4
