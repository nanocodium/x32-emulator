import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def s(va, maxlen=120):
    o = va - base
    if not (0 <= o < len(img)):
        return None
    e = img.find(b"\x00", o, o + maxlen)
    try:
        return img[o:e].decode("ascii")
    except Exception:
        return None

# find all references to the "io/dspio.cpp" string
for name in (b"io/dspio.cpp", b"io/fpgaio.cpp"):
    i = img.find(name)
    if i < 0:
        print(name, "not found")
        continue
    va = base + i
    pat = struct.pack("<I", va)
    refs = []
    st = 0
    while True:
        j = img.find(pat, st)
        if j < 0:
            break
        refs.append(base + j)
        st = j + 1
    print(f"{name.decode()} @ {va:#x}: literal refs {[hex(r) for r in refs]}")

# scan BL callers of the DSP helper functions
targets = {
    0x8012B21C: "dsp_transfer_words",
    0x8012B2D4: "dsp_write_regs",
    0x8012A554: "dsp_cmd_hi",
    0x8012B374: "dsp_write_mask",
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
    print(f"{name} {t:#x}: callers {[hex(c) for c in hits[t][:16]]}")
