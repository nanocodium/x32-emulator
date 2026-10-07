import collections

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()

hist = collections.Counter()
for i in range(1937):
    off = 0x60C + i * 6
    v = int.from_bytes(mix[off:off + 6], "little")
    top3 = (v >> 45) & 0x7
    if top3 == 0:
        sub = (v >> 40) & 0x1F
        hist[("000 group", sub)] += 1
    else:
        hist[(f"top3={top3:03b}", (v >> 42) & 0x3F)] += 1

for k, n in sorted(hist.items(), key=lambda kv: -kv[1]):
    print(f"  {k}: {n}")
