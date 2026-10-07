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

# callers of the FPGA probe / reset function
targets = {
    0x80135FB4: "fpga_probe(reset+stat/id)",
    0x80135E9C: "fpga_transfer_cmd",
    0x80135CD0: "transfer_buf",
    0x80135AB8: "send_bytes",
}
hits = {t: [] for t in targets}
for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    if (w >> 28) == 0xE and (w & 0x0F000000) == 0x0B000000:
        imm = w & 0xFFFFFF
        if imm & 0x800000:
            imm -= 0x1000000
        tgt = base + off + 8 + imm * 4
        if tgt in hits:
            hits[tgt].append(base + off)
for t, name in targets.items():
    print(f"{name} {t:#x}: callers {[hex(c) for c in hits[t][:12]]}")

print()
print("literal pool 0x80136090..0x80136160:")
for va in range(0x80136090, 0x80136160, 4):
    v = struct.unpack_from("<I", img, va - base)[0]
    txt = ""
    if base <= v < base + len(img):
        t = s(v)
        if t and len(t) > 1 and all(32 <= ord(c) < 127 for c in t):
            txt = t
    print(f"{va:#010x}: {v:#010x} {txt}")
