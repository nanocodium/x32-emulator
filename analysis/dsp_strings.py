import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def refs_of(needle):
    i = img.find(needle)
    if i < 0:
        return None, []
    va = base + i
    pat = struct.pack("<I", va)
    out = []
    st = 0
    while True:
        j = img.find(pat, st)
        if j < 0:
            break
        out.append(base + j)
        st = j + 1
    return va, out

for needle in (b"binary/mixdsp_image_48k_2", b"binary/fxdsp_image_48k_2",
               b"Cannot find dsp boot image", b"DSP boot failed",
               b"DSP DMA scatter table too complex"):
    va, r = refs_of(needle)
    print(f"{needle.decode()}: str@{va if va is None else hex(va)} literal-refs={[hex(x) for x in r]}")

# BL callers of dsp boot-ish address found near hw_dsp usage
# first inspect code around the literal refs
for r in refs_of(b"Cannot find dsp boot image")[1] + refs_of(b"DSP boot failed")[1]:
    print("code near", hex(r))
