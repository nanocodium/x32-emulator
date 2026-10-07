import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def u32(va):
    o = va - base
    return struct.unpack_from("<I", img, o)[0] if 0 <= o <= len(img) - 4 else None

# literal at 0x8012B998 holds the DSP state global address
g = u32(0x8012B998)
print(f"state global = {g:#010x}")

# find all literal references to g
pat = struct.pack("<I", g)
refs = []
st = 0
while True:
    j = img.find(pat, st)
    if j < 0:
        break
    refs.append(base + j)
    st = j + 1
print("literal refs:", [hex(r) for r in refs])

# for each ref, find the LDR that targets it (code reading/writing the global)
for r in refs:
    for off in range(max(0, r - base - 0x1000), r - base, 4):
        w = struct.unpack_from("<I", img, off)[0]
        if (w >> 28) == 0xE and (w & 0x0FF00000) == 0x05900000 and (w & 0x000F0000) == 0x000F0000:
            tgt = base + off + 8 + (w & 0xFFF)
            if tgt == r:
                rd = (w >> 12) & 0xF
                print(f"  code {base+off:#010x}: ldr r{rd}, [pc] -> {r:#x}")
