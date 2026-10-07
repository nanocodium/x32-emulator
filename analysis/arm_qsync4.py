"""Disassemble around 0x800087E4 (only caller of DSP sync-all)."""
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

# enclosing function start
off = 0x800087E4 - base
while off > 0:
    v = struct.unpack_from('<I', data, off)[0]
    if (v & 0xFFFFC000) == 0xE92D4000 and (v & 0x4000):
        break
    off -= 4
print('enclosing func: %08x' % (base+off))
for ins in md.disasm(data[off:0x800087E4-base+0x60], base+off):
    print('%08x: %-8s %s' % (ins.address, ins.mnemonic, ins.op_str))
print('== BL callers of enclosing func ==')
me = base + off
for o in range(0, len(data)-4, 4):
    v = struct.unpack_from('<I', data, o)[0]
    if (v & 0xFF000000) == 0xEB000000:
        imm = v & 0xFFFFFF
        if imm & 0x800000: imm -= 0x1000000
        if base+o+8+imm*4 == me:
            print('  BL %08x' % (base+o))
