import collections
import struct

PERM = (0, 1, 3, 2, 4, 5)
UNIT = {0x04: 4, 0x05: 6}
ZERO = {0x01, 0x02}


def code_words(path):
    d = open(path, "rb").read()
    pos = 0x600
    out = []
    while pos + 12 <= len(d):
        tag, count, addr = struct.unpack_from("<III", d, pos)
        pos += 12
        if tag == 0:
            break
        if tag in ZERO:
            continue
        if tag not in UNIT:
            print(f"  {path}: unknown tag {tag:#x} at {pos - 12:#x}")
            break
        size = count * UNIT[tag]
        if UNIT[tag] == 6:
            for i in range(count):
                w = d[pos + i * 6: pos + i * 6 + 6]
                out.append(int.from_bytes(bytes(w[p] for p in PERM), "little"))
            size = (size + 11) // 12 * 12
        pos += size
        while pos % 4:
            pos += 1
    return out


def hist(words):
    h = collections.Counter()
    for v in words:
        t3 = (v >> 45) & 7
        sub = (v >> 40) & 0x1F
        if t3 in (1, 2) or (t3 == 0 and sub in (1,)):
            h[((v >> 20) & 7, (v >> 12) & 0xFF)] += 1
    return h


for name, path in (
        ("openx32 dsp1.ldr", r"D:\x32\analysis\openx32\dsp1.ldr"),
        ("stock mixdsp", r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2")):
    ws = code_words(path)
    h = hist(ws)
    tot = sum(h.values())
    cu3 = sum(n for (cu, op), n in h.items() if cu == 3)
    print(f"{name}: {len(ws)} code words, {tot} compute words, CU=3: {cu3}")
    for (cu, op), n in h.most_common(14):
        print(f"   CU={cu} op=0x{op:02x} x{n}")
