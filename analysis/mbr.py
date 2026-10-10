#!/usr/bin/env python3
"""MBR partitions of an SD image."""
import struct
import sys

d = open(sys.argv[1], 'rb').read(512)
print('mbr sig', d[510:512].hex())
for i in range(4):
    o = 0x1BE + i*16
    t, st, ns = d[o+4], struct.unpack_from('<I', d, o+8)[0], struct.unpack_from('<I', d, o+12)[0]
    print('p%d type %02x start_lba %d nsec %d byteoff 0x%x' % (i, t, st, ns, st*512))
