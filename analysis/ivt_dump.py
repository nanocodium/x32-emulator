for name in ("mixdsp_image_48k_2", "fxdsp_image_48k_2"):
    d = open(rf"D:\x32\analysis\decrypted_413\binary\{name}", "rb").read()
    base = len(d) - 0x600
    print(name, f"FINAL payload @file {base:#x}")
    for i in range(0x00, 0x30):
        v = int.from_bytes(d[base + i * 6: base + i * 6 + 6], "little")
        if v:
            print(f"   {0x90000 + i:06x}: {v:012x}")
