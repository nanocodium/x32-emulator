"""Resolve literals in DSP lock/send funcs; find stores to flag addrs."""
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

def lit(addr, imm):
    t = addr + 8 + imm
    v = struct.unpack_from('<I', data, t-base)[0]
    return t, v

print('== 80135674/801356ac with literals ==')
for ins in md.disasm(data[0x135674:0x13570c], base+0x135674):
    extra = ''
    if ins.mnemonic == 'ldr' and '#' in ins.op_str and '[pc' in ins.op_str:
        try:
            imm = int(ins.op_str.split('#')[1].rstrip(']'), 0)
            t, v = lit(ins.address, imm)
            extra = ' ; [%08x]=%08x' % (t, v)
        except Exception as e: extra = ' ??'
    print('%08x: %-8s %s%s' % (ins.address, ins.mnemonic, ins.op_str, extra))

flags = set()
for ins in md.disasm(data[0x135674:0x13570c], base+0x135674):
    if ins.mnemonic == 'ldr' and '[pc' in ins.op_str and '#' in ins.op_str:
        try:
            imm = int(ins.op_str.split('#')[1].rstrip(']'), 0)
            t, v = lit(ins.address, imm)
            if 0x80000000 <= v < 0x82000000: flags.add(v)
        except Exception: pass
print('flag addrs:', ['%08x' % f for f in sorted(flags)])
print('== stores to flag addrs ==')
for off in range(0, len(data)-4, 4):
    pass
# scan str/strb with [rn, #imm] is complex; instead find LDRs referencing flags
for off in range(0, len(data)-4, 4):
    v = struct.unpack_from('<I', data, off)[0]
print('== all code refs loading flag addrs ==')
count = 0
for off in range(0, len(data), 4):
    a = base+off
    # ldr rt, [pc, #imm] encoding: 0xE59F0000 mask
    v = struct.unpack_from('<I', data, off)[0]
    if (v & 0xFFFF0000) == 0xE59F0000:
        imm = v & 0xFFF
        if v & 0x00800000: t = a+8+imm
        else: t = a+8-imm
        if 0 <= t-base < len(data)-4:
            lv = struct.unpack_from('<I', data, t-base)[0]
            if lv in flags:
                print('LDR %08x -> flag %08x' % (a, lv))
                count += 1
                if count > 40: break
