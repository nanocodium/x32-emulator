#!/usr/bin/env python3
"""Disassemble node-sync candidates with corrected mapping (VA=file+0x7FFFF000)."""
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM

LOAD = 0x7FFFF000
d = open("D:/x32/emulator/run4/dcpapp.elf", "rb").read()
md = Cs(CS_ARCH_ARM, CS_MODE_ARM)

def dump(va, nins=48):
    off = va - LOAD
    sub = d[off:off + nins * 4]
    print("=== VA %08x (file 0x%x) ===" % (va, off), flush=True)
    for ins in md.disasm(sub, va):
        print("  %08x: %08x  %-10s %s" % (ins.address, int.from_bytes(ins.bytes, "little"), ins.mnemonic, ins.op_str), flush=True)

for va in (0x80036EDC, 0x80036F2C, 0x80037614, 0x80037660):
    dump(va)
print("done", flush=True)
