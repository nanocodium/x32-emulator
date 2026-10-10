#!/usr/bin/env python3
"""Find BL callers of the channel-table builder + disassemble caller context.
Usage: arm_callers.py FUNCADDR [CTX_LINES]
Windows capstone python."""
import struct
import sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000
func = int(sys.argv[1], 16)
ctx = int(sys.argv[2]) if len(sys.argv) > 2 else 40
md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
md.skipdata = True

callers = []
for off in range(0, len(data) - 4, 4):
    v = struct.unpack_from('<I', data, off)[0]
    if (v & 0xFF000000) == 0xEB000000:
        imm = v & 0xFFFFFF
        if imm & 0x800000:
            imm -= 0x1000000
        if base + off + 8 + imm*4 == func:
            callers.append(base + off)
print('callers of %08x: %s' % (func, ['0x%08x' % c for c in callers[:20]]))
for c in callers[:6]:
    print('===== context before BL at %08x =====' % c)
    o0 = max(0, c - base - ctx*4)
    for ins in md.disasm(data[o0:o0 + ctx*4 + 4], base + o0):
        mark = '>>>' if ins.address == c else '   '
        print('%s %08x: %-8s %s' % (mark, ins.address, ins.mnemonic, ins.op_str))
