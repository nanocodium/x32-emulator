import struct, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
d = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def u32(va):
    o = va - base
    return struct.unpack_from("<I", d, o)[0] if 0 <= o <= len(d) - 4 else None

def s(va):
    o = va - base
    if not (0 <= o < len(d)):
        return None
    e = d.find(b"\x00", o)
    return d[o:e].decode("ascii", "replace")

print("=== table @0x80161BD8 (162 x 8 bytes) ===")
tot = 0
for i in range(162):
    a = u32(0x80161BD8 + i * 8)
    b = u32(0x80161BDC + i * 8)
    tot += b or 0
    if i < 40:
        print(f"  [{i:3d}] start={a:8d} size_kb={b:8d} bytes={(b or 0) << 10}")
print("sum size bytes =", tot << 10)

print()
print("=== literal pool 0x800118C8..0x800119D0 ===")
for va in range(0x800118C8, 0x800119D0, 4):
    v = u32(va)
    txt = None
    if v and base <= v < base + len(d):
        t = s(v)
        if t and len(t) > 2 and all(32 <= ord(c) < 127 for c in t):
            txt = t
    print(f"  {va:#010x}: {v:#010x}" + (f'  "{txt}"' if txt else ""))

print()
print("=== literal pool 0x800108A8..0x800108C0 ===")
for va in range(0x800108A8, 0x800108C0, 4):
    v = u32(va)
    txt = None
    if v and base <= v < base + len(d):
        t = s(v)
        if t and len(t) > 2 and all(32 <= ord(c) < 127 for c in t):
            txt = t
    print(f"  {va:#010x}: {v:#010x}" + (f'  "{txt}"' if txt else ""))
