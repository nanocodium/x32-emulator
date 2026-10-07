for name, path in (("mix", r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2"),
                   ("fx", r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2")):
    d = open(path, "rb").read()
    n = (len(d) - 0x60C) // 6
    print(name)
    for i in range(min(n, 4000)):
        b = [d[0x60C + i * 6 + p] for p in (4, 2, 3, 1, 0, 5)]
        v = int.from_bytes(bytes(b), "little")
        if (v >> 40) & 0xFF in (0x06, 0x07):
            rel = v & 0xFFFFFF
            if rel & 0x800000:
                rel -= 0x1000000
            if -4 <= rel <= 4:
                print(f"  @{0x90100 + i:06x}: rel={rel}"
                      f"  word={v:012x}")
