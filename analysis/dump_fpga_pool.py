import struct
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def s(va, maxlen=120):
    o = va - base
    if not (0 <= o < len(img)):
        return None
    e = img.find(b"\x00", o, o + maxlen)
    t = img[o:e]
    try:
        return t.decode("ascii")
    except Exception:
        return repr(t)

# dump the literal pool around the fpgaio probe (0x80136090..0x80136160)
for va in range(0x80136080, 0x80136180, 4):
    v = struct.unpack_from("<I", img, va - base)[0]
    txt = None
    if base <= v < base + len(img):
        t = s(v)
        if t and len(t) > 2 and all(32 <= ord(c) < 127 for c in t):
            txt = t
    print(f"{va:#010x}: {v:#010x} {txt or ''}")
