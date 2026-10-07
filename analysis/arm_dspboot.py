"""Disassemble ARM DSP boot function 0x80129D8C (post-handshake behavior)."""
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

def show(lo, hi):
    print('==== %08x-%08x ====' % (base+lo, base+hi))
    for ins in md.disasm(data[lo:hi], base+lo):
        print('%08x: %-8s %s' % (ins.address, ins.mnemonic, ins.op_str))

show(0x129d8c, 0x129e40)
