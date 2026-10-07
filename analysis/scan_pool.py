import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

lo, hi = 0x80134500, 0x80134610
for insn in md.disasm(img, base):
    if insn.mnemonic != "ldr":
        continue
    op = insn.op_str
    if "[pc," not in op:
        continue
    try:
        imm = int(op.split("#")[1].rstrip("]"), 0)
    except Exception:
        continue
    tgt = insn.address + 8 + imm
    if lo <= tgt <= hi:
        val = struct.unpack_from("<I", img, tgt - base)[0]
        comment = ""
        if 0x80148000 <= val <= 0x80162000:
            off = val - base
            end = img.index(b"\x00", off)
            comment = repr(img[off:end].decode(errors="replace").encode("ascii", "replace").decode())
        print(f"{insn.address:#010x}: {insn.mnemonic} {insn.op_str}  -> [{tgt:#x}] = {val:#010x} {comment}")
