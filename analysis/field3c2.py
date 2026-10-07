import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

# STR Rt, [Rn, #0x3C] : cond=1110 010 P=1 U=1 B=0 W=0 L=0, imm12=0x3C
# compare with Rn wildcard
print("STR [rX, #0x3C] sites:")
for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    if (w & 0xFFF0F000) == 0xE580003C:
        rn = (w >> 16) & 0xF
        rt = (w >> 12) & 0xF
        print(f"  {base+off:#010x}: str r{rt}, [r{rn}, #0x3c]")

print()
print("STR [rX, #0x38]/#0x40 sites (nearby fields):")
for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    for imm, tag in ((0x38, "0x38"), (0x40, "0x40")):
        if (w & 0xFFF0F000) == (0xE5800000 | imm):
            rn = (w >> 16) & 0xF
            rt = (w >> 12) & 0xF
            print(f"  {base+off:#010x}: str r{rt}, [r{rn}, #{tag}]")
