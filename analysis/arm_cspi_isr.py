"""Disassemble the low-RAM CSPI1 stream handler region + vectors."""
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True
for ins in md.disasm(data[0:0x290], base):
    extra = ''
    if ins.mnemonic in ('ldr', 'str') and '[pc' in ins.op_str and '#' in ins.op_str:
        imm = int(ins.op_str.split('#')[1].rstrip(']'), 0)
        t = ins.address + 8 + imm
        if 0 <= t - base < len(data) - 4:
            extra = ' ; [%08x]=%08x' % (t, struct.unpack_from('<I', data, t - base)[0])
    print('%08x: %-8s %s%s' % (ins.address, ins.mnemonic, ins.op_str, extra))
