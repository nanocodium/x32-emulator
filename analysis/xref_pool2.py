import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def va(off): return base + off
def s(x):
    o = x - base
    if not (0 <= o < len(img)):
        return None
    e = img.find(b"\x00", o)
    t = img[o:e]
    try:
        return t.decode("ascii")
    except Exception:
        return None

# find code sites (ldr literals) targeting the error-string literal pool
pool = {0x801344F8 + i * 4 for i in range(40)}
for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    if (w >> 28) == 0xE and (w & 0x0FF00000) == 0x05900000 and (w & 0x000F0000) == 0x000F0000:
        tgt = va(off) + 8 + (w & 0xFFF)
        if tgt in pool:
            rd = (w >> 12) & 0xF
            val = struct.unpack_from("<I", img, tgt - base)[0] if 0 <= tgt - base < len(img) - 4 else 0
            txt = s(val) if val else None
            print(f"code {va(off):#010x} -> literal {tgt:#010x} -> {val:#010x} {txt!r}")
