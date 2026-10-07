"""Resolve sync-all literals; find callers + data refs of 0x80037AC4."""
import struct

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000

def litword(at):
    v = struct.unpack_from('<I', data, at-base)[0]
    return v

for at, imm in ((0x80037AC8, 0x10), (0x80037AD0, 0x0C)):
    t = at + 8 + imm
    print('ldr at %08x -> [%08x] = %08x' % (at, t, litword(t)))

me = 0x80037AC4
print('== direct BL callers of %08x ==' % me)
for off in range(0, len(data)-4, 4):
    v = struct.unpack_from('<I', data, off)[0]
    if (v & 0xFF000000) == 0xEB000000:
        imm = v & 0xFFFFFF
        if imm & 0x800000: imm -= 0x1000000
        if base+off+8+imm*4 == me:
            print('  BL %08x' % (base+off))
print('== data refs to %08x (first 20) ==' % me)
needle = struct.pack('<I', me)
idx, n = 0, 0
while True:
    idx = data.find(needle, idx)
    if idx < 0: break
    print('  ref at %08x' % (base+idx))
    idx += 4
    n += 1
    if n >= 20: break
