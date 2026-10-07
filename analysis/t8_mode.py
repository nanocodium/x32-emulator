exec(open(r"D:\x32\analysis\align_score.py").read().split("ALU = ")[0])
import collections

for name, path, lo, hi in (
        ("mix", r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", 0x90100, 0x90891),
        ("openx32", r"D:\x32\analysis\openx32\dsp1.ldr", 0, 0)):
    ws = code_words(path)
    base = 0x90100 if name == "mix" else None
    if name == "openx32":
        # first code section address for openx32
        import struct
        d = open(path, "rb").read()
        t, c, a = struct.unpack_from("<III", d, 0x600)
        base, lo, hi = a, a, a + c
    stat = collections.Counter()
    for i, v in enumerate(ws):
        sub = (v >> 40) & 0xFF
        if sub not in (6, 7):
            continue
        ia = base + i
        a24 = v & 0xFFFFFF
        rel = a24 - (1 << 24) if a24 & 0x800000 else a24
        stat[(sub, "rel_in", lo <= ia + rel < hi)] += 1
        stat[(sub, "abs_in", lo <= a24 < hi)] += 1
    print(name, f"code {lo:#x}-{hi:#x}", dict(stat))
