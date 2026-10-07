import struct
from pathlib import Path
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN
data = Path(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin').read_bytes()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True
targets = {0x8013cb48, 0x8013cb7c}
for off in range(0, min(len(data), 0x180000), 4):
    v = struct.unpack_from('<I', data, off)[0]
    if (v & 0x0f000000) == 0x0b000000:
        delta = v & 0xffffff
        if delta & 0x800000: delta -= 0x1000000
        target = base + off + 8 + delta*4
        if target in targets:
            print('CALL %08x -> %08x' % (base+off, target))
for ins in md.disasm(data[0x13cad8:0x13cb7c], base+0x13cad8):
    extra = ''
    if ins.mnemonic == 'ldr' and '[pc' in ins.op_str:
        off = int(ins.op_str.split('#')[1].rstrip(']'), 0) if '#' in ins.op_str else 0
        addr = ins.address+8+off-base
        if 0 <= addr <= len(data)-4: extra = ' ; %08x' % struct.unpack_from('<I',data,addr)[0]
    print('%08x: %-8s %s%s' % (ins.address, ins.mnemonic, ins.op_str, extra))
