"""BL-scan callers of DSP queue/flush/send functions."""
import struct, sys

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000
want = {0x8012B530, 0x8012B58C, 0x8012B588, 0x8013541C, 0x8013551C,
        0x80135720, 0x80135674, 0x801356AC, 0x80148084, 0x80147304,
        0x801471DC, 0x80148160, 0x80147EC0, 0x801485A4, 0x801482F8}
for off in range(0, len(data)-4, 4):
    v = struct.unpack_from('<I', data, off)[0]
    if (v & 0xFF000000) == 0xEB000000:
        imm = v & 0xFFFFFF
        if imm & 0x800000: imm -= 0x1000000
        tgt = base+off+8+imm*4
        if tgt in want:
            print('BL %08x -> %08x' % (base+off, tgt))
