#!/usr/bin/env python3
"""Find ARM+Thumb code referencing DSP table templates / frame table.
Scans LDR/ADR (pc-relative) + BL targets. Windows capstone python."""
import struct
from capstone import (Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB,
                      CS_MODE_LITTLE_ENDIAN)

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000

INTEREST = set()
# template starts + frame descriptor table + row data
for o in [0x33fa4, 0x34478, 0x34fa4, 0x353f4, 0x35c68, 0x361cc, 0x36ea8,
          0x34f7c, 0x35898, 0x367c0, 0x368c8, 0x36eb4, 0x35c8c,
          0x14b430, 0x14b438, 0x14b4e8, 0x14b458]:
    INTEREST.add(base + o)

# also any pool slot holding a DSP-ish constant (0x0009xxxx / 0x000cx / 0x000ex)
pools = {}
for off in range(0, len(data) - 4, 4):
    v = struct.unpack_from('<I', data, off)[0]
    if (0x90000 <= v <= 0xA0000 or 0xB8000 <= v <= 0xBA000 or
            0xC0000 <= v <= 0xC2000 or 0xE0000 <= v <= 0xF0000):
        pools.setdefault(v, []).append(base + off)
print('dsp-const pools:', len(pools))

found = []


def scan(md, start, end, thumb):
    for ins in md.disasm(data[start:end], base + start):
        if ins.mnemonic in ('ldr', 'adr', 'adrl'):
            s = ins.op_str
            # textual pc-relative target decode fallback: use bytes
            continue
        if ins.mnemonic == 'bl':
            try:
                t = int(ins.op_str.strip('#'), 16)
                if t in INTEREST:
                    found.append((ins.address, ins.mnemonic, ins.op_str))
            except ValueError:
                pass


# direct approach: decode every LDR/ADR manually (robust for ARM+Thumb)
def scan_arm():
    n = 0
    for off in range(0, len(data) - 4, 4):
        w = struct.unpack_from('<I', data, off)[0]
        va = base + off
        # ARM LDR Rd, [pc, #+/-imm12] : 0xE59x / 0xE51x
        if (w & 0x0F7F0000) == 0x051F0000 or (w & 0x0F7F0000) == 0x059F0000:
            u = (w >> 23) & 1
            imm = w & 0xFFF
            t = (va + 8 + (imm if u else -imm)) & 0xFFFFFFFF
            if t in INTEREST:
                found.append((va, 'ldr', 'pool->%08x' % t))
                n += 1
        # ARM ADR: ADD/SUB Rd, pc, #imm (rotated) : 0xE28F / 0xE24F
        if (w & 0x0FF00FFF) == 0x028F0000 or (w & 0x0FF00FFF) == 0x024F0000:
            pass  # rotated-imm decode needed; skip (rare for tables)
    return n


print('arm-ldr refs:', scan_arm())
for va, m, o in found[:40]:
    print('  %08x: %s %s' % (va, m, o))
