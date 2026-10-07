"""Disassemble ARM CSPI1/DSP driver region; find all BL callers."""
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

funcs = set()
for ins in md.disasm(data[0x135400:0x135800], base+0x135400):
    if ins.mnemonic == 'push' and 'lr' in ins.op_str:
        funcs.add(ins.address)
print('candidate funcs:', ['%08x' % f for f in sorted(funcs)])
print('---- callers ----')
for off in range(0, len(data)-4, 4):
    v = struct.unpack_from('<I', data, off)[0]
    # BL encoding: 0xEBxxxxxx
    if (v & 0xFF000000) == 0xEB000000:
        imm = v & 0xFFFFFF
        if imm & 0x800000: imm -= 0x1000000
        tgt = base+off+8+imm*4
        if 0x80135400 <= tgt < 0x80135800:
            print('BL %08x -> %08x' % (base+off, tgt))
