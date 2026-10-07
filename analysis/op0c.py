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


# For T1/T3 words with op8 == 0x0C, show neighborhood context (mix).
ws = list(words(mix, 0x60C, 1937))
hits = []
for i, v in enumerate(ws):
    t3 = (v >> 45) & 7
    if t3 in (1, 2) and ((v >> 16) & 0xFF) in (0x0C, 0x0D):
        hits.append(i)
print(f"mix: {len(hits)} T1/T3 words with op8 0x0C/0x0D, first at:")
for i in hits[:5]:
    print(f"  @{0x90100 + i:06x} word={ws[i]:012x}")
    for k in range(max(0, i - 2), i + 3):
        marker = " <<<" if k == i else ""
        print(f"    {0x90100 + k:06x}: {ws[k]:012x}{marker}")
