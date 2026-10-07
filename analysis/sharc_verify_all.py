fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2", "rb").read()
mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
PERM = (4, 2, 3, 1, 0, 5)

UNIT = {0x01: 0, 0x02: 0, 0x03: 0, 0x07: 0, 0x08: 0, 0x09: 0, 0x0A: 0,
        0x0F: 0, 0x11: 0, 0x17: 0, 0x18: 0, 0x19: 0, 0x1A: 0,
        0x04: 4, 0x0B: 4, 0x14: 4, 0x05: 6, 0x0C: 6, 0x15: 6,
        0x06: 6, 0x0D: 6, 0x0E: 6, 0x16: 6, 0x10: 8, 0x12: 8,
        0x13: 2}


def sections(d):
    pos = 0x600
    out = []
    while pos + 12 <= len(d):
        tag, count, addr = int.from_bytes(d[pos:pos + 4], "little"), \
            int.from_bytes(d[pos + 4:pos + 8], "little"), \
            int.from_bytes(d[pos + 8:pos + 12], "little")
        if tag > 0x1A:
            break
        pos += 12
        if tag in UNIT and UNIT[tag] > 0:
            data = pos
            size = count * UNIT[tag]
            if UNIT[tag] == 6:
                size = (size + 11) // 12 * 12
            pos += size
            out.append((tag, addr, data, count))
        elif tag == 0:
            break
        else:
            out.append((tag, addr, None, count))
            continue
        while pos % 4 and pos < len(d):
            pos += 1
    return out


def branch_report(name, d):
    for tag, addr, data, count in sections(d):
        if tag != 0x05:
            continue
        worst = []
        total = inr = 0
        for i in range(count):
            b = [d[data + i * 6 + p] for p in PERM]
            v = int.from_bytes(bytes(b), "little")
            if (v >> 40) & 0xFF in (0x06, 0x07):
                total += 1
                rel = v & 0xFFFFFF
                if rel & 0x800000:
                    rel -= 0x1000000
                t0 = 0x90100 + i + rel
                if 0x90000 <= t0 < 0xE2000:
                    inr += 1
                else:
                    worst.append((addr + i, rel, t0))
        print(f"  {name} section @0x{addr:x}: {count} words, "
              f"{inr}/{total} branch targets in-range"
              + (f"  BAD: {worst[:4]}" if worst else ""))


branch_report("mix", mix)
branch_report("fx", fx)
