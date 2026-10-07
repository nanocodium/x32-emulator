"""Dump pointer tables at 0x8014BB20/38; disassemble BL callers."""
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

print('== words 8014bae0-8014bb60 ==')
for off in range(0x14bae0, 0x14bb60, 4):
    v = struct.unpack_from('<I', data, off)[0]
    mark = ''
    if 0x80000000 <= v < 0x80400000: mark = '  <-- code ptr?'
    print('  %08x: %08x%s' % (base+off, v, mark))

def show(lo, hi):
    print('==== %08x-%08x ====' % (base+lo, base+hi))
    for ins in md.disasm(data[lo:hi], base+lo):
        print('%08x: %-8s %s' % (ins.address, ins.mnemonic, ins.op_str))

show(0x037a80, 0x037b00)
