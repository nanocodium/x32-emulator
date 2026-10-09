"""Disassemble the ARM DSP boot-stream sender 0x8013541C with literals."""
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True
lo, hi = 0x8013541C, 0x8013551C
for ins in md.disasm(data[lo - base:hi - base], lo):
    extra = ''
    if ins.mnemonic == 'ldr' and '[pc' in ins.op_str and '#' in ins.op_str:
        imm = int(ins.op_str.split('#')[1].rstrip(']'), 0)
        t = ins.address + 8 + imm
        extra = ' ; =%08x' % struct.unpack_from('<I', data, t - base)[0]
    print('%08x: %-8s %s%s' % (ins.address, ins.mnemonic, ins.op_str, extra))
