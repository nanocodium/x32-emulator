#!/usr/bin/env python3
"""Resolve the r5-root pool + caller constants statically."""
import struct

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000


def u32(va):
    return struct.unpack_from('<I', data, va - base)[0]


# caller 0x800ECA38 context: pools used
for va in (0x800ec9d0, 0x800eca34):
    print('pool @%08x = %08x' % (va, u32(va)))
# r0 pool for builder call + r2/r7 chain bases
print('builder-call r0 pool @0x800eca34 =', '%08x' % u32(0x800eca34))
# the 0x8003561c function: find its own pools (templates it loads)
print('--- LDR pools used inside 0x8003561c..0x8003588c ---')
import re

code = data[0x3561c:0x3588c]
for m in re.finditer(rb'', code):
    pass
# manual: find E59F (LDR pc-rel) and resolve
for off in range(0, len(code) - 4, 4):
    w = struct.unpack_from('<I', code, off)[0]
    if (w & 0x0F7F0000) in (0x051F0000, 0x059F0000):
        u = (w >> 23) & 1
        imm = w & 0xFFF
        va = base + 0x3561c + off
        t = (va + 8 + (imm if u else -imm)) & 0xFFFFFFFF
        if 0x80000000 <= t < 0x80000000 + len(data):
            print('  %08x: LDR pool 0x%08x = %08x' % (va, t, u32(t)))
