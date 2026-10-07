import struct
import itertools

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
PERM = (4, 2, 3, 1, 0, 5)

print("direct branches in mix program:")
for i in range(1937):
    b = [mix[0x60C + i * 6 + p] for p in PERM]
    v = int.from_bytes(bytes(b), "little")
    if (v >> 40) & 0xFF in (0x06, 0x07):
        rel = v & 0xFFFFFF
        if rel & 0x800000:
            rel -= 0x1000000
        print(f"  {0x90100 + i:06x}: rel={rel:+#x} target={0x90100 + i + rel:06x}")

print()
print("INIT32 byte-order float plausibility test (mix, several sections):")


def floats_ok(u):
    f = struct.unpack("<f", struct.pack("<I", u))[0]
    if f != f:
        return False
    a = abs(f)
    return (1e-6 <= a <= 1e6) or a == 0.0


totals = {}
for perm in itertools.permutations(range(4)):
    good = 0
    total = 0
    for sec_start in (0x2A16, 0x2A5E, 0x3000, 0x4000):
        for i in range(64):
            off = sec_start + i * 4
            if off + 4 > len(mix):
                continue
            u = int.from_bytes(bytes(mix[off + p] for p in perm), "little")
            total += 1
            if floats_ok(u):
                good += 1
    totals[perm] = good / total

for perm, frac in sorted(totals.items(), key=lambda kv: -kv[1]):
    print(f"  perm={perm}: {frac:.1%}")
