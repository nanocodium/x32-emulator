#!/usr/bin/env python3
"""Disassemble an ARM range of dcpapp.bin. Usage: arm_dis.py START END."""
import struct
import sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
base = 0x80000000
start = int(sys.argv[1], 16)
end = int(sys.argv[2], 16)
md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
md.skipdata = True
for ins in md.disasm(data[start-base:start-base+(end-start)], start):
    print('%08x: %-8s %s' % (ins.address, ins.mnemonic, ins.op_str))
