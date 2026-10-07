import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

lo, hi = 0x8013CB7C, 0x8013D080
for insn in md.disasm(img[lo - base:hi - base], lo):
    if insn.mnemonic == "ldr" and "[pc," in insn.op_str:
        try:
            imm = int(insn.op_str.split("#")[1].rstrip("]"), 0)
        except Exception:
            continue
        tgt = insn.address + 8 + imm
        if base <= tgt < base + len(img):
            val = struct.unpack_from("<I", img, tgt - base)[0]
            comment = ""
            if 0x80140000 <= val <= 0x80170000:
                off = val - base
                end = img.index(b"\x00", off)
                comment = repr(img[off:end][:40])
            print(f"{insn.address:#010x}: {insn.mnemonic} {insn.op_str:<20} -> {val:#010x} {comment}")
    elif insn.mnemonic in ("str", "ldr") and "ip" in insn.op_str and "#-0x" in insn.op_str:
        pass
