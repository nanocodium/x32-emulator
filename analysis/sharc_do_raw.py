mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
PERM = (4, 2, 3, 1, 0, 5)

shown = 0
for i in range(1937):
    b = [mix[0x60C + i * 6 + p] for p in PERM]
    v = int.from_bytes(bytes(b), "little")
    if (v >> 40) & 0x1F == 0x0C and shown < 12:
        shown += 1
        print(f"@{0x90100 + i:06x}: {v:012x}")
        print(f"   bits 39-24: {(v >> 24) & 0xFFFF:04x}  "
              f"bits 23-16: {(v >> 16) & 0xFF:02x}  "
              f"bits 15-0: {v & 0xFFFF:04x}  bits 31-16: {(v >> 16) & 0xFFFF:04x}")
