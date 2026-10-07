import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000


def rd32(a):
    return struct.unpack_from("<I", img, a - base)[0]


def cstr(a):
    off = a - base
    end = img.index(b"\x00", off)
    return img[off:end].decode(errors="replace")


vt = 0x8015EF38
print("RTTI before FM vtable:")
print("  -0x8:", hex(rd32(vt - 8)))
print("  -0x4:", hex(rd32(vt - 4)), "->", cstr(rd32(vt - 4) + 4) if 0x80000000 <= rd32(vt - 4) < 0x80000000 + len(img) else "?")
print()
print("FM vtable slots:")
for i in range(24):
    p = rd32(vt + 4 * i)
    print(f"  [{i:2}] {p:#010x}")

print()
print("strb to [rX,#0x10] in 0x8011C000-0x80122000:")
md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
region = img[0x8011C000 - base:0x80122000 - base]
for insn in md.disasm(region, 0x8011C000):
    if insn.mnemonic in ("strb", "str") and "#0x10]" in insn.op_str and "[r" in insn.op_str:
        print(f"  {insn.address:#010x}: {insn.mnemonic} {insn.op_str}")
