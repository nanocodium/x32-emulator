import re
import collections

# collect 8-bit opcode patterns from the chapter-7 tables
codes = set()
pat = re.compile(r'([01]{4}) ([01]{4})')
for line in open(r"D:\x32\analysis\inst_cmp.txt", encoding="utf-8",
                 errors="replace"):
    m = pat.search(line)
    if m:
        code = int(m.group(1) + m.group(2), 2)
        codes.add(code)
print(f"collected {len(codes)} 8-bit opcode patterns")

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
      if (v >> 45) & 7 in (1, 2, 4)]  # T1, T3, T6a (all have compute)
print(f"compute-class words: {len(ws)}")

for width in (7, 8):
    print(f"\n=== {width}-bit windows ===")
    results = []
    for lo in range(0, 41 - width):
        hit = 0
        for v in ws:
            code = (v >> lo) & ((1 << width) - 1)
            if code in codes:
                hit += 1
        results.append((hit / len(ws), lo))
    results.sort(reverse=True)
    for frac, lo in results[:6]:
        print(f"  bits {lo + width - 1}-{lo}: {frac:.1%} valid opcodes")
