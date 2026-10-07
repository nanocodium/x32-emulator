import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def u32(va):
    o = va - base
    return struct.unpack_from("<I", img, o)[0] if 0 <= o <= len(img) - 4 else None

def s(va, maxlen=100):
    o = va - base
    if not (0 <= o < len(img)):
        return None
    e = img.find(b"\x00", o, o + maxlen)
    try:
        return img[o:e].decode("ascii")
    except Exception:
        return None

# dump presumed vtable at 0x8015CAA0
print("vtable-ish dump @0x8015CAA0:")
for i in range(20):
    va = 0x8015CAA0 + i * 4
    v = u32(va)
    print(f"  {va:#010x}: {v:#010x}")

# strings near it
print()
print("strings in 0x8015C980..0x8015CB80:")
for va in range(0x8015C980, 0x8015CB80, 4):
    v = u32(va)
    if v and base <= v < base + len(img):
        t = s(v)
        if t and len(t) > 2 and all(32 <= ord(c) < 127 for c in t):
            print(f"  {va:#010x} -> {v:#010x} {t!r}")

# literal references to the vtable pointer
pat = struct.pack("<I", 0x8015CAA0)
refs = []
st = 0
while True:
    j = img.find(pat, st)
    if j < 0:
        break
    refs.append(base + j)
    st = j + 1
print()
print("literal refs to vtable:", [hex(r) for r in refs])
