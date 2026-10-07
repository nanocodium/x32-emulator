import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def s(va, maxlen=100):
    o = va - base
    if not (0 <= o < len(img)):
        return None
    e = img.find(b"\x00", o, o + maxlen)
    return img[o:e].decode("ascii", "replace")

for va in (0x801612C8, 0x801612D8, 0x80161314):
    print(f"string {va:#x}: {s(va)!r}")

targets = {0x80135FB4: "device_probe_reset", 0x80135E9C: "transfer_cmd", 0x80135CD0: "transfer_buf"}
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
    print(f"{name} {t:#x}: {len(hits[t])} callers: {[hex(c) for c in hits[t][:10]]}")

# search for interesting strings near the probe area
for pat in [b"FPGA", b"DSP", b"MCU", b"ID", b"version", b"unknown device", b"Unknown", b"device"]:
    i = img.find(pat)
    while i >= 0 and i < len(img):
        t = s(base + i)
        if t and len(t) < 60:
            print(f"  str @{base+i:#x}: {t!r}")
        i = img.find(pat, i + 1)
        if i > 0x400000:
            break
