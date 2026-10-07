import struct, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
d = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def u32(va):
    o = va - base
    return struct.unpack_from("<I", d, o)[0] if 0 <= o <= len(d) - 4 else None

def s(va, maxlen=80):
    o = va - base
    if not (0 <= o < len(d)):
        return None
    e = d.find(b"\x00", o, o + maxlen)
    return d[o:e].decode("ascii", "replace")

print("=== table @0x80149A6C (162 x 8 bytes) ===")
tot = 0
for i in range(162):
    a = u32(0x80149A6C + i * 8)
    b = u32(0x80149A70 + i * 8)
    tot += b or 0
    if i < 50:
        print(f"  [{i:3d}] a={a:10d} (0x{a or 0:08x})  b={b:10d} (0x{b or 0:08x})")
print("sum b =", tot)
print()
for va in [0x8015EDC4, 0x801615A4, 0x8016CDB4, 0x8016CE34, 0x8016CDA8, 0x8016CDAC, 0x8016CE40, 0x8016CDE0, 0x8016CDD0, 0x8016CDD4, 0x8016CDDC, 0x8016CDB0]:
    t = s(va)
    print(f"{va:#010x}: {t!r}")
