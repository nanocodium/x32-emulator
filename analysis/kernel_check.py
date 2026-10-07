for name in ("fxdsp_image_48k_2", "mixdsp_image_48k_2"):
    d = open(rf"D:\x32\analysis\decrypted_413\binary\{name}", "rb").read()
    nz = [i for i in range(256) if any(d[i * 6:i * 6 + 6])]
    print(name, "nonzero kernel words:", len(nz), "first/last:",
          hex(nz[0]) if nz else None, hex(nz[-1]) if nz else None)
    for i in range(0xe8, 0x100):
        v = int.from_bytes(d[i * 6:i * 6 + 6], "little")
        if v:
            print(f"   {0x90000 + i:06x}: {v:012x}")
