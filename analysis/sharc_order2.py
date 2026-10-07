import collections


def bitrev8(b):
    return int(f"{b:08b}"[::-1], 2)


mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()


def hist(d, start, count, tf):
    h = collections.Counter()
    for i in range(count):
        b = list(d[start + i * 6: start + i * 6 + 6])
        b = tf(b)
        v = int.from_bytes(bytes(b), "little")
        h[(v >> 42) & 0x3F] += 1
    return h


def show(name, h, total):
    tops = sorted(h.items(), key=lambda kv: -kv[1])[:8]
    s = " ".join(f"{k:02x}:{n * 100 // total}%" for k, n in tops)
    print(f"  {name:16s} {s}")


tf_orig = lambda b: b
tf_bitrev = lambda b: [bitrev8(x) for x in b]
tf_rev = lambda b: b[::-1]
tf_bitrev_rev = lambda b: [bitrev8(x) for x in b[::-1]]

for label, tf in (("orig", tf_orig), ("bitrev", tf_bitrev),
                  ("rev", tf_rev), ("bitrev+rev", tf_bitrev_rev)):
    print(f"transform {label}:")
    hk = hist(mix, 0x20, (0x600 - 0x20) // 6, tf)
    show("kernel", hk, sum(hk.values()))
    h1 = hist(mix, 0x60C, 400, tf)
    show("section1", h1, sum(h1.values()))
    print()
