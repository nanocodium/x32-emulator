"""Disassemble DSP flush primitives + runtime queue callers."""
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

def show(lo, hi, n=48):
    print('==== %08x-%08x ====' % (base+lo, base+hi))
    c = 0
    for ins in md.disasm(data[lo:hi], base+lo):
        print('%08x: %-8s %s' % (ins.address, ins.mnemonic, ins.op_str))
        c += 1
        if c >= n: break

show(0x148084, 0x148160)
show(0x147304, 0x147360)
show(0x1471dc, 0x147240)
