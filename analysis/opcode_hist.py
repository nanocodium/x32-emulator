import re
import collections

names = {}
pat = re.compile(r'^\s*(\S.*?)\s{2,}([01]{4}) ([01]{4})\s')
for line in open(r"D:\x32\analysis\inst_cmp.txt", encoding="utf-8",
                 errors="replace"):
    m = pat.search(line.rstrip())
    if m:
        code = int(m.group(2) + m.group(3), 2)
        names.setdefault(code, m.group(1).strip())

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2",
           "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2",
          "rb").read()
PERM = (0, 1, 3, 2, 4, 5)


def words(d, start, count):
    for i in range(count):
        w = d[start + i * 6: start + i * 6 + 6]
        yield int.from_bytes(bytes(w[p] for p in PERM), "little")


ws = [v for v in list(words(mix, 0x60C, 1937)) +
      list(words(fx, 0x60C, 820))
      if (v >> 45) & 7 in (1, 2, 4)]

for lo, hi in ((16, 23), (16, 22), (17, 23), (14, 21), (15, 22)):
    width = hi - lo + 1
    h = collections.Counter((v >> lo) & ((1 << width) - 1) for v in ws)
    total = len(ws)
    print(f"\nbits {hi}-{lo}: top values")
    for code, n in h.most_common(10):
        label = names.get(code, "?")
        if hi == 22 and lo == 16:
            full = code << 1  # 7-bit table entries shifted
            label = names.get(full, names.get(code, "?"))
        print(f"  {code:0{width}b} ({code:02x}) x{n:4d}  {label[:60]}")
