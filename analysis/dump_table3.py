import struct, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
d = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def u32(va):
    o = va - base
    return struct.unpack_from("<I", d, o)[0] if 0 <= o <= len(d) - 4 else None

def s(va, maxlen=120):
    o = va - base
    if not (0 <= o < len(d)):
        return None
    e = d.find(b"\x00", o, o + maxlen)
    return d[o:e].decode("ascii", "replace")

total = 0
rows = []
for i in range(162):
    a = u32(0x80149A6C + i * 8)
    b = u32(0x80149A70 + i * 8)
    name = s(a) if a else None
    rows.append((i, a, b, name))
    if b and b < 1 << 30:
        total += b
for i, a, b, name in rows:
    print(f"[{i:3d}] size={b:>8} name={name!r}")
print("sum sizes (<1G) =", total)
