import collections
import struct

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()


def top6_hist(d, start, count):
    hist = collections.Counter()
    for i in range(count):
        off = start + i * 6
        v = int.from_bytes(d[off:off + 6], "little")
        hist[(v >> 42) & 0x3F] += 1
    return hist


kernel = top6_hist(mix, 0x20, (0x600 - 0x20) // 6)
sec1 = top6_hist(mix, 0x60C, 1937)      # first INIT_DM32 section (program?)
tables = top6_hist(mix, 0x3384, 40)     # parameter-table data (floats)

print("top6 histogram (kernel | section1 | tables):")
for k in range(0x40):
    a, b, c = kernel.get(k, 0), sec1.get(k, 0), tables.get(k, 0)
    if a or b or c:
        print(f"  {k:#04x} ({k:06b}): kernel={a:<4} sec1={b:<4} tables={c}")

print()
print("kernel words read:", sum(kernel.values()))
print("section1 words read:", sum(sec1.values()))
