import struct

for name in ("mixdsp_image_48k_2", "fxdsp_image_48k_2"):
    d = open(rf"D:\x32\analysis\decrypted_413\binary\{name}", "rb").read()
    sig = b"\x05\x00\x00\x00"
    hits = []
    i = 0
    while True:
        j = d.find(sig, i)
        if j < 0:
            break
        hits.append(j)
        i = j + 1
    print(name, len(d), "sig hits:", len(hits))
    print("  first 24:", [hex(x) for x in hits[:24]])
    for h in hits[:10]:
        if h >= 0x600 and h + 12 <= len(d):
            print(f"    @{h:#x}: {d[h:h+12].hex(' ')}")

    # Test candidate block lengths: data starts at 0x60C; look for the next
    # header signature exactly at 0x60C + L*6 (48-bit words) for various L.
    w = lambda o: struct.unpack_from("<I", d, o)[0]
    print("  header words @0x600:", [hex(w(0x600 + 4 * k)) for k in range(4)])
    for L in (w(0x604), w(0x608) & 0xFFFF, w(0x60C) & 0xFFFF, 0x100):
        for unit in (4, 6):
            pos = 0x60C + L * unit
            if pos + 4 <= len(d):
                print(f"    L={L:#x} unit={unit}: pos={pos:#x} word={w(pos):#010x}")
