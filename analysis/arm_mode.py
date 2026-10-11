#!/usr/bin/env python3
"""ARM vs Thumb check at builder + caller."""
import struct

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000


def u32(va):
    return struct.unpack_from('<I', data, va - base)[0]


def u16(va):
    return struct.unpack_from('<H', data, va - base)[0]


for va in (0x8003561c, 0x800eca38, 0x80035724):
    print('%08x: ARM32=%08x...' % (va, u32(va)))
    print('         Thumb16=%04x %04x' % (u16(va), u16(va+2)))
# ARM push {r4-r8,lr} = 0xE92D41F0 ; Thumb push = 0xB5xx
# ARM BL = 0xEBxxxxxx
print('is 0x800eca38 ARM BL?', hex(u32(0x800eca38) & 0xFF000000))
