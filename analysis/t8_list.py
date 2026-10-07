exec(open(r"D:\x32\analysis\align_score.py").read().split("ALU = ")[0])
ws = code_words(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2")
for i, v in enumerate(ws):
    if (v >> 40) & 0xFF in (6, 7):
        ia = 0x90100 + i
        a24 = v & 0xFFFFFF
        print(f"{ia:06x}: {v:012x}  b31-24={(v >> 24) & 0xFF:02x} "
              f"a24={a24:06x} ia+rel={ia + (a24 - (1 << 24) if a24 & 0x800000 else a24):06x}")
