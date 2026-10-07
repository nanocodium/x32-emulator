import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000
G = 0x801A7B70

pat = struct.pack("<I", G)
refs = []
st = 0
while True:
    j = img.find(pat, st)
    if j < 0:
        break
    refs.append(base + j)
    st = j + 1
print(f"literal refs to {G:#x}: {[hex(r) for r in refs]}")

# find code sites loading these literal slots
sites = []
for r in refs:
    for off in range(max(0, r - base - 0x1000), r - base, 4):
        w = struct.unpack_from("<I", img, off)[0]
        if (w >> 28) == 0xE and (w & 0x0FF00000) == 0x05900000 and (w & 0x000F0000) == 0x000F0000:
            tgt = base + off + 8 + (w & 0xFFF)
            if tgt == r:
                sites.append(base + off)
print("code sites:", [hex(s) for s in sites])
