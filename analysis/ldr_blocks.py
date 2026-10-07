import struct

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2", "rb").read()
ldr = open(r"D:\x32\analysis\openx32\dsp1.ldr", "rb").read()

print("sizes: mix", len(mix), "fx", len(fx), "dsp1.ldr", len(ldr))
print("first 0x600 identical mix/fx:", mix[:0x600] == fx[:0x600])
n = min(len(ldr), 0x600)
print(f"first {n:#x} bytes identical to dsp1.ldr (mix):", mix[:n] == ldr[:n])


def w(buf, off):
    return struct.unpack_from("<I", buf, off)[0]


print("\nwords around 0x600 (mix):")
for o in range(0x5F0, 0x680, 4):
    print(f"  @{o:#06x}: {w(mix, o):08x}")

print("\nfirst 12-byte block candidates after 0x600 (mix):")
o = 0x600
for _ in range(8):
    tag, addr, cnt = w(mix, o), w(mix, o + 4), w(mix, o + 8)
    print(f"  @{o:#06x}: tag={tag:#010x} addr={addr:#010x} count={cnt:#x}")
    nxt = o + 12 + cnt * 4
    print(f"          next would be @{nxt:#x} (size {len(mix):#x}, in range {nxt < len(mix)})")
    if nxt >= len(mix) or cnt > 100000:
        break
    o = nxt
