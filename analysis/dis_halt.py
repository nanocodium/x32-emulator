#!/usr/bin/env python3
"""Disassemble dcpapp around the halt point (VA 0x80140320 = file 0x141320).
Usage (Windows python): python dis_halt.py
"""
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM

LOAD = 0x7FFFF000  # VA = file_off + LOAD
path = "D:/x32/emulator/run4/dcpapp.elf"
d = open(path, "rb").read()

def va2off(va):
    return va - LOAD

# window: VA 0x8013F000..0x80141800
start_va, end_va = 0x8013F000, 0x80141800
code = d[va2off(start_va):va2off(end_va)]
md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
md.detail = False

# find function starts (PUSH-style STMFD with LR: 0xE92DxxxF or 0xE92Dxxxx with bit14+... just 0xE92D)
funcs = set()
for i in range(0, len(code) - 4, 4):
    import struct
    w = struct.unpack("<I", code[i:i+4])[0]
    if (w & 0xFFFF0000) == 0xE92D0000 and (w & 0x4000):
        funcs.add(start_va + i)

print("candidate func starts near halt:", [hex(f) for f in sorted(funcs) if 0x8013F800 < f < 0x80141800], flush=True)
print("=== disasm VA 0x80140000..0x80140A00 ===", flush=True)
sub = d[va2off(0x80140000):va2off(0x80140A00)]
for ins in md.disasm(sub, 0x80140000):
    mark = "  <-- HALT" if ins.address == 0x80140328 else ""
    print("  %08x: %08x  %-10s %s%s" % (ins.address, int.from_bytes(ins.bytes, "little"), ins.mnemonic, ins.op_str, mark), flush=True)
print("insns done", flush=True)
