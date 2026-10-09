"""Disassemble suspected DMA helpers called by the CSPI1 sender, with literals."""
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True


def show(lo, hi):
    print('==== %08x-%08x ====' % (lo, hi))
    for ins in md.disasm(data[lo - base:hi - base], lo):
        extra = ''
        if ins.mnemonic == 'ldr' and '[pc' in ins.op_str and '#' in ins.op_str:
            imm = int(ins.op_str.split('#')[1].rstrip(']'), 0)
            t = ins.address + 8 + imm
            if 0 <= t - base < len(data) - 4:
                extra = ' ; =%08x' % struct.unpack_from('<I', data, t - base)[0]
        print('%08x: %-8s %s%s' % (ins.address, ins.mnemonic, ins.op_str, extra))


show(0x8013BA14, 0x8013BB80)
show(0x8000023C, 0x80000290)
show(0x80140BC4, 0x80140C20)
