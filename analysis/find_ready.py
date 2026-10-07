import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000
G = 0x801A7B70

def is_ldr_literal(w):
    return (w >> 28) == 0xE and (w & 0x0FF00000) == 0x05900000 and (w & 0x000F0000) == 0x000F0000

def is_store_imm(w, imm):
    # STR/STRB immediate: bits 27-26=01, L=0
    return (w & 0x0C000000) == 0x04000000 and (w & 0x00100000) == 0 and (w & 0xFFF) == imm

sites = []
for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    if not is_ldr_literal(w):
        continue
    tgt = base + off + 8 + (w & 0xFFF)
    if not (0 <= tgt - base <= len(img) - 4):
        continue
    val = struct.unpack_from("<I", img, tgt - base)[0]
    if val != G:
        continue
    rd = (w >> 12) & 0xF
    # scan ahead 30 instructions for a store using rd as base with imm 0x10
    for k in range(1, 201):
        o2 = off + k * 4
        if o2 + 4 > len(img):
            break
        w2 = struct.unpack_from("<I", img, o2)[0]
        if is_store_imm(w2, 0x10) and ((w2 >> 16) & 0xF) == rd:
            is_byte = (w2 & 0x00400000) != 0
            rt = (w2 >> 12) & 0xF
            sites.append((base + off, base + o2, "strb" if is_byte else "str", rd, rt, val))
print(f"candidate store sites to [reg+0x10] where reg={G:#x}:")
for s in sites:
    print(f"  load @{s[0]:#x} -> {s[2]} r{s[4]}, [r{s[3]}, #0x10] @{s[1]:#x}")
