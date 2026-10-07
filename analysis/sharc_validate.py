import collections

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2", "rb").read()

PERM = (4, 2, 3, 1, 0, 5)


def load_words(d, start, count):
    out = []
    for i in range(count):
        b = [d[start + i * 6 + p] for p in PERM]
        out.append(int.from_bytes(bytes(b), "little"))
    return out


def itype(v):
    top3 = (v >> 45) & 7
    if top3 == 0:
        sub = (v >> 40) & 0x1F
        names = {0x01: "T2", 0x02: "T6b", 0x04: "T7", 0x06: "T8a",
                 0x07: "T8b", 0x08: "T9a", 0x09: "T9b", 0x0A: "T11a",
                 0x0B: "T11b", 0x0C: "T12a", 0x0D: "T12b", 0x0E: "T13",
                 0x0F: "T17", 0x10: "T14", 0x11: "T14", 0x12: "T14",
                 0x13: "T14", 0x14: "T18", 0x15: "T19", 0x16: "T19",
                 0x17: "T19"}
        return names.get(sub, f"T?({sub:02x})")
    return {1: "T1", 2: "T3", 3: "T4/5", 4: "T6a/16", 5: "T15",
            6: "T10a", 7: "T10b"}[top3]


for name, d, start, count in (("mix", mix, 0x60C, 1937),
                              ("fx", fx, 0x60C, 300)):
    vals = load_words(d, start, count)
    h = collections.Counter(itype(v) for v in vals)
    print(f"{name} types:", " ".join(f"{k}:{v}" for k, v in h.most_common()))
    inrange = 0
    total = 0
    for i, v in enumerate(vals):
        if (v >> 40) & 0xFF in (0x06, 0x07):
            total += 1
            rel = v & 0xFFFFFF
            if rel & 0x800000:
                rel -= 0x1000000
            t0 = 0x90100 + i + rel
            t1 = 0x90100 + i + 1 + rel
            if 0x90000 <= t0 < 0xE2000:
                inrange += 1
            elif 0x90000 <= t1 < 0xE2000:
                inrange += 1
                print(f"  branch@{i:04x} matched +1 convention")
    print(f"  direct branches: {inrange}/{total} targets in range")

vals = load_words(mix, 0x60C, 40)
print("\nfirst 40 decoded words of mix program:")
for i, v in enumerate(vals):
    print(f"  {0x90100 + i:06x}: {v:012x}  {itype(v)}")
