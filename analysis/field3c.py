import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

# Scan for STR Rt, [Rn, #0x3C]  (ARM: cond=1110 010 P=1 U=1 B=0 W=0 L=0)
# encoding: 0xE580003C | (Rn<<16) | (Rt<<12)
print("stores to [rX, #0x3C]:")
hits = []
for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    if (w & 0xFFFFF000) == 0xE580003C:
        rn = (w >> 16) & 0xF
        rt = (w >> 12) & 0xF
        hits.append((base + off, rn, rt))
for va, rn, rt in hits:
    print(f"  {va:#010x}: str r{rt}, [r{rn}, #0x3c]")

# Also stores with writeback / other addressing modes near this field
print()
print("other forms (LDR/STR with +0x3C variants):")
for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    imm = w & 0xFFF
    if imm == 0x3C and (w >> 28) == 0xE:
        op = (w >> 20) & 0xFF
        if op in (0x58, 0x59, 0x50, 0x51, 0x48, 0x49, 0x40, 0x41):
            rn = (w >> 16) & 0xF
            rt = (w >> 12) & 0xF
            kind = "ldr" if (op & 1) else "str"
            print(f"  {base+off:#010x}: {kind} r{rt}, [r{rn}, #0x3c] op={op:#x}")
