"""Find ARM firmware references to CSPI bases and DSP driver call sites."""
import struct, sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

# 1. literal pool hits for CSPI bases
targets = {0x43FA4000: 'CSPI1', 0x50004000: 'CSPI2', 0x50010000: 'CSPI3'}
for off in range(0, len(data)-4, 4):
    v = struct.unpack_from('<I', data, off)[0]
    if v in targets:
        print('LIT %08x: %s' % (base+off, targets[v]))

print('---- code refs near dspio (0x8012B21C) ----')
for ins in md.disasm(data[0x12B21C:0x12B340], base+0x12B21C):
    print('%08x: %-8s %s' % (ins.address, ins.mnemonic, ins.op_str))
