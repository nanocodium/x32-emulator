d = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
PERM = (4, 2, 3, 1, 0, 5)


def word(addr):
    i = addr - 0x90100
    b = [d[0x60C + i * 6 + p] for p in PERM]
    return int.from_bytes(bytes(b), "little")


NAMES = {0x01: "T2", 0x02: "T6b", 0x04: "T7", 0x06: "T8a", 0x07: "T8b",
         0x08: "T9a", 0x09: "T9b", 0x0A: "T11a", 0x0B: "T11b",
         0x0C: "T12a", 0x0D: "T12b", 0x0E: "T13", 0x0F: "T17",
         0x10: "T14", 0x11: "T14", 0x12: "T14", 0x13: "T14",
         0x14: "T18", 0x15: "T19", 0x16: "T19", 0x17: "T19"}


def cls(v):
    top3 = (v >> 45) & 7
    if top3 == 0:
        return NAMES.get((v >> 40) & 0x1F, f"T?{((v >> 40) & 0x1F):02x}")
    return {1: "T1", 2: "T3", 3: "T4/5", 4: "T6a/16", 5: "T15",
            6: "T10a", 7: "T10b"}[top3]


for base in (0x90c18, 0x90ba0, 0x90ff0, 0x91150):
    print(f"around 0x{base:x}:")
    for a in range(base, base + 20):
        v = word(a)
        extra = ""
        if cls(v) in ("T8a", "T8b"):
            rel = v & 0xFFFFFF
            if rel & 0x800000:
                rel -= 0x1000000
            extra = f"  rel={rel:+#x} tgt={a + rel:06x}/{a + 1 + rel:06x}"
        print(f"  {a:06x}: {v:012x} {cls(v)}{extra}")
    print()
