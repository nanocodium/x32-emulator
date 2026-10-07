import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def u32(va):
    o = va - base
    return struct.unpack_from("<I", img, o)[0] if 0 <= o <= len(img) - 4 else None

def s(va, maxlen=120):
    o = va - base
    if not (0 <= o < len(img)):
        return None
    e = img.find(b"\x00", o, o + maxlen)
    try:
        return img[o:e].decode("ascii")
    except Exception:
        return None

# scan the literal pool region of the 0x800EA1xx module for ASCII pointers
print("strings referenced from 0x8015B300..0x8015B600:")
seen = set()
for va in range(0x8015B300, 0x8015B600, 4):
    v = u32(va)
    if v and base <= v < base + len(img):
        t = s(v)
        if t and len(t) >= 3 and all(32 <= ord(c) < 127 for c in t) and t not in seen:
            seen.add(t)
            print(f"  pool {va:#010x} -> {v:#010x} {t!r}")

# also dump direct ASCII sequences in that region
print()
print("raw ASCII in 0x8015B300..0x8015B600:")
i = 0x8015B300 - base
end = 0x8015B600 - base
while i < end:
    if 32 <= img[i] < 127:
        j = i
        while j < end and 32 <= img[j] < 127:
            j += 1
        if j - i >= 4:
            print(f"  {base+i:#010x}: {img[i:j].decode('ascii')!r}")
        i = j
    else:
        i += 1
