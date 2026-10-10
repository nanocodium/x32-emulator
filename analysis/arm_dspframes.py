#!/usr/bin/env python3
"""Find ARM code referencing DSP frame addresses (c088c/e0e32 pools)
and dump the DSP-address table around them. Windows capstone python."""
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000
md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
md.detail = True

print('--- DSP addr table around file 0x14b450 ---')
for k in range(-6, 30):
    v = struct.unpack_from('<I', data, 0x14b450 + k*4)[0]
    print('  file 0x%x (arm 0x%08x): %08x' % (0x14b450+k*4, base+0x14b450+k*4, v))

# interesting pool slots: addresses whose CONTENT is a DSP frame base
want_content = {0xc088c, 0xe0e32, 0xc0080, 0xe0000, 0xe06ca, 0xe0aa2,
                0xe0b45, 0xe0d39, 0xe0ead, 0xe0e92, 0xb8f68}
pool_hits = {}
for off in range(0, len(data)-4, 4):
    v = struct.unpack_from('<I', data, off)[0]
    if v in want_content:
        pool_hits.setdefault(v, []).append(base+off)
print('--- literal pools holding DSP frame bases ---')
for v, addrs in sorted(pool_hits.items()):
    print('  content %05x at %s' % (v, ['0x%08x' % a for a in addrs[:6]]))

# find LDR [pc,#k] referencing those pool slots
targets = set()
for addrs in pool_hits.values():
    targets.update(addrs)
print('--- code LDRs referencing those pools (first 30) ---')
n = 0
for ins in md.disasm(data, base):
    if ins.mnemonic != 'ldr':
        continue
    for op in ins.operands:
        if op.type == 2 and op.mem.base == 15:  # pc-relative
            t = (ins.address + 8 + op.mem.disp) & 0xFFFFFFFF
            if t in targets:
                print('  %08x: %s %s   ; -> pool 0x%08x' % (ins.address, ins.mnemonic, ins.op_str, t))
                n += 1
                if n > 30:
                    break
    if n > 30:
        break
