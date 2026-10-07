import collections

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2",
           "rb").read()
PERM = (0, 1, 3, 2, 4, 5)


def word_at(i):
    w = mix[0x60C + i * 6: 0x60C + i * 6 + 6]
    return w, int.from_bytes(bytes(w[p] for p in PERM), "little")


targets = {0x0C, 0x10, 0x12, 0x03, 0x28, 0x2C, 0x60, 0x68}
seen = collections.Counter()
for i in range(1937):
    w, v = word_at(i)
    t3 = (v >> 45) & 7
    if t3 not in (1, 2):
        continue
    op = (v >> 12) & 0xFF
    if op in targets and seen[op] < 2:
        seen[op] += 1
        print(f"op=0x{op:02x} @{0x90100 + i:06x} value={v:012x} "
              f"bytes=[{' '.join(f'{b:02x}' for b in w)}]")
        print(f"   bits 22-0 = 0x{v & 0x7FFFFF:06x}  "
              f"CU={(v >> 20) & 7:03b} bits19-12=0x{op:02x} "
              f"rn={(v >> 8) & 0xF} rx={(v >> 4) & 0xF} ry={v & 0xF}")
        for k in range(max(0, i - 2), i + 3):
            wk, vk = word_at(k)
            mark = " <<<" if k == i else ""
            print(f"     {0x90100 + k:06x}: {vk:012x}{mark}")
        print()
