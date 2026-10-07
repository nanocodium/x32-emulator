"""Who sets DSP flag 0x801A8F08? Check 0x8013535C + 0x80135A54 regions."""
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

def show(lo, hi):
    print('==== %08x-%08x ====' % (base+lo, base+hi))
    for ins in md.disasm(data[lo:hi], base+lo):
        print('%08x: %-8s %s' % (ins.address, ins.mnemonic, ins.op_str))

show(0x135340, 0x135420)
show(0x135a40, 0x135a80)
show(0x136f00, 0x136f60)
show(0x137640, 0x137680)
