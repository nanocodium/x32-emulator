import collections
import struct

PERM = (0, 1, 2, 3, 4, 5)


def code_words(path):
    d = open(path, "rb").read()
    pos = 0x600
    out = []
    while pos + 12 <= len(d):
        tag, count, addr = struct.unpack_from("<III", d, pos)
        pos += 12
        if tag == 0:
            break
        if tag in (1, 2):
            continue
        unit = {4: 4, 5: 6}.get(tag)
        if unit is None:
            break
        if unit == 6:
            for i in range(count):
                w = d[pos + i * 6: pos + i * 6 + 6]
                out.append(int.from_bytes(bytes(w[p] for p in PERM), "little"))
        size = count * unit
        if unit == 6:
            size = (size + 11) // 12 * 12
        pos += size
        while pos % 4:
            pos += 1
    return out


ALU = {0x01, 0x02, 0x05, 0x06, 0x09, 0x0A, 0x0B, 0x25, 0x26, 0x29, 0x2A,
       0x22, 0x30, 0x21, 0x40, 0x41, 0x42, 0x43, 0x61, 0x62, 0x63,
       0x81, 0x82, 0x91, 0x92, 0x89, 0x8A, 0xA2, 0xB0, 0xA1, 0xA5, 0xBD,
       0xAD, 0xC1, 0xD9, 0xC9, 0xDD, 0xCD, 0xDA, 0xCA, 0xC4, 0xC5, 0xE0,
       0xE1, 0xE2, 0xE3}
SHF = {0x00, 0x20, 0x04, 0x24, 0x08, 0xC4, 0xC0, 0xC8, 0xCC, 0x44, 0x4C,
       0x64, 0x6C, 0x40, 0x48, 0x80, 0x84, 0x88, 0x8C, 0x90, 0x94}


def documented(cu, op):
    if cu == 0:
        return op == 0 or op in ALU or (op & 0xF0) in (0x70, 0xF0)
    if cu == 1:
        if op == 0x30:
            return True
        if op & 0x40 or op & 0x80:
            return (op & 0x06) in (0, 2, 4, 6)
        return op in (0x00, 0x14, 0x16) or (op & 0xF6) == 0 or (op & 0xF8) == 0x18
    if cu == 2:
        return op in SHF
    return cu >= 4


def score(words, shift):
    good = tot = 0
    c = collections.Counter()
    for v in words:
        t3 = (v >> 45) & 7
        if t3 not in (1, 2):
            continue
        f = (v >> shift) if shift >= 0 else (v << -shift)
        f &= 0x7FFFFF
        cu, op = (f >> 20) & 7, (f >> 12) & 0xFF
        tot += 1
        if documented(cu, op):
            good += 1
        c[(cu, op)] += 1
    return good, tot, c


for name, path in (("openx32", r"D:\x32\analysis\openx32\dsp1.ldr"),
                   ("stock mix", r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2")):
    ws = code_words(path)
    for s in (0, 1, -1, 2):
        g, t, c = score(ws, s)
        top = " ".join(f"{cu}:{op:02x}x{n}" for (cu, op), n in c.most_common(6))
        print(f"{name} shift {s:+d}: documented {g}/{t} = {g / t:.0%}   top: {top}")
