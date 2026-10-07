import struct
import sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

lo = int(sys.argv[1], 16)
hi = int(sys.argv[2], 16)

md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

for insn in md.disasm(img, base):
    if insn.mnemonic != "ldr" or "[pc," not in insn.op_str:
        continue
    try:
        imm = int(insn.op_str.split("#")[1].rstrip("]"), 0)
    except Exception:
        continue
    tgt = insn.address + 8 + imm
    if lo <= tgt <= hi:
        val = struct.unpack_from("<I", img, tgt - base)[0]
        comment = ""
        if 0x80140000 <= val <= 0x80170000:
            off = val - base
            try:
                end = img.index(b"\x00", off)
            except ValueError:
                end = min(off + 48, len(img))
            comment = repr(img[off:end][:48])
        print(f"{insn.address:#010x}: ldr -> [{tgt:#x}] = {val:#010x} {comment}")
