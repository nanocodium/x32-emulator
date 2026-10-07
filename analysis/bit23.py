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


h_t2 = collections.Counter()
h_t1 = collections.Counter()
for d, start, count in ((mix, 0x60C, 1937), (fx, 0x60C, 820),
                        (fx, 0x195C, 2661)):
    for v in words(d, start, count):
        t3 = (v >> 45) & 7
        sub = (v >> 40) & 0x1F
        op7 = (v >> 16) & 0x7F
        f23 = (v >> 23) & 1
        if t3 == 0 and sub in (0x01, 0x02):
            h_t2[(op7, f23)] += 1
        elif t3 == 1:
            h_t1[(op7, f23)] += 1

print("pure compute (T2/T6b): op7 -> bit23=0 / bit23=1")
ops = sorted({k[0] for k in h_t2})
for op in ops:
    a, b = h_t2[(op, 0)], h_t2[(op, 1)]
    print(f"  op7=0x{op:02x}: {a:4d} / {b:4d}")
print()
print("T1 words: op7 -> bit23=0 / bit23=1 (bit23 = PM DREG bit0 if T1)")
ops = sorted({k[0] for k in h_t1})
for op in ops[:20]:
    a, b = h_t1[(op, 0)], h_t1[(op, 1)]
    print(f"  op7=0x{op:02x}: {a:4d} / {b:4d}")
