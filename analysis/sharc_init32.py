import struct
import itertools

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()

off = 0x600
sections = []
while off + 12 <= len(mix):
    tag, count, addr = struct.unpack_from("<III", mix, off)
    hdr = off
    off += 12
    if tag == 0x00:
        sections.append((tag, count, addr, hdr, off, 6))
        break
    unit = {0x01: 0, 0x02: 0, 0x04: 4, 0x05: 6}.get(tag)
    if unit is None:
        print(f"unknown tag {tag:02x} at {hdr:x}")
        break
    data_off = off
    off += count * unit
    sections.append((tag, count, addr, hdr, data_off, unit))

init32 = [s for s in sections if s[0] == 0x04 and s[1] >= 16]
print(f"INIT32 sections with >=16 words: {len(init32)}")
for s in init32[:5]:
    print(f"  hdr@{s[3]:x} count={s[1]} addr=0x{s[2]:x} data@{s[4]:x}")

totals = {}
for perm in itertools.permutations(range(4)):
    good = total = 0
    for s in init32[:30]:
        for i in range(min(s[1], 64)):
            o = s[4] + i * 4
            u = int.from_bytes(bytes(mix[o + p] for p in perm), "little")
            total += 1
            f = struct.unpack("<f", struct.pack("<I", u))[0]
            a = abs(f)
            if f == 0.0 or (f == f and 1e-4 <= a <= 1e6):
                good += 1
    totals[perm] = good / total

for perm, frac in sorted(totals.items(), key=lambda kv: -kv[1])[:8]:
    print(f"  perm={perm}: {frac:.1%}")

print()
print("first 8 words of first INIT32 section under LE and rotated pairs:")
s = init32[0]
for i in range(8):
    o = s[4] + i * 4
    le = int.from_bytes(mix[o:o + 4], "little")
    be = int.from_bytes(mix[o:o + 4], "big")
    sw = int.from_bytes(mix[o:o + 2] + mix[o + 2:o + 4][::-1], "little")
    print(f"  {i}: LE={le:08x} BE={be:08x} halfswap={sw:08x}  "
          f"LEf={struct.unpack('<f', struct.pack('<I', le))[0]:.6g} "
          f"BEf={struct.unpack('>f', mix[o:o + 4])[0]:.6g}")
