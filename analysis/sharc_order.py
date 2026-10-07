import collections

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()


def bitrev8(b):
    return int(f"{b:08b}"[::-1], 2)


def words(d, start, count, transform):
    out = []
    for i in range(count):
        b = list(d[start + i * 6: start + i * 6 + 6])
        b = transform(b)
        out.append(int.from_bytes(bytes(b), "little"))
    return out


def compute_fraction(vals):
    good = 0
    hist = collections.Counter()
    for v in vals:
        top6 = (v >> 42) & 0x3F
        hist[top6] += 1
        if 0x08 <= top6 <= 0x27 or 0x30 <= top6 <= 0x3F:
            good += 1
    return good / max(1, len(vals)), hist


def idt(b):
    return b


def revbytes(b):
    return b[::-1]


def bitrev(b):
    return [bitrev8(x) for x in b]


def bitrev_rev(b):
    return [bitrev8(x) for x in b[::-1]]


def swap16(b):
    return [b[2], b[3], b[0], b[1], b[4], b[5]]


def swap32_48(b):
    return b[4], b[5], b[0], b[1], b[2], b[3]


transforms = {
    "LE as-is": idt,
    "byte-reversed": revbytes,
    "bitrev bytes": bitrev,
    "bitrev+reversed": bitrev_rev,
    "swap16 groups": swap16,
    "swap32/16": swap32_48,
}

print("kernel region 0x20-0x600, fraction in compute classes:")
for name, t in transforms.items():
    vals = words(mix, 0x20, (0x600 - 0x20) // 6, t)
    frac, _ = compute_fraction(vals)
    print(f"  {name:18s}: {frac:.2%}")

print()
print("section1 region, fraction in compute classes:")
for name, t in transforms.items():
    vals = words(mix, 0x60C, 200, t)
    frac, _ = compute_fraction(vals)
    print(f"  {name:18s}: {frac:.2%}")
