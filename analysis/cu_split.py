import collections

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2",
           "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2",
          "rb").read()
PERM = (0, 1, 3, 2, 4, 5)


def words(d, start, count):
    for i in range(count):
        w = d[start + i * 6: start + i * 6 + 6]
        yield int.from_bytes(bytes(w[p] for p in PERM), "little")


h = {1: collections.Counter(), 2: collections.Counter(),
     21: collections.Counter()}
for d, start, count in ((mix, 0x60C, 1937), (fx, 0x60C, 820),
                        (fx, 0x195C, 2661)):
    for v in words(d, start, count):
        t3 = (v >> 45) & 7
        if t3 == 1:
            h[1][((v >> 20) & 7, (v >> 12) & 0xFF)] += 1
        elif t3 == 2:
            h[2][((v >> 20) & 7, (v >> 12) & 0xFF)] += 1
        elif t3 == 0 and ((v >> 40) & 0x1F) in (1, 2):
            h[21][((v >> 20) & 7, (v >> 12) & 0xFF)] += 1

for key, name in ((1, "T1"), (2, "T3a"), (21, "T2/T6b")):
    print(f"{name}: {sum(h[key].values())} words; top (CU,op):")
    for (cu, op), n in h[key].most_common(12):
        print(f"  CU={cu:03b} op=0x{op:02x} x{n}")
    print()
