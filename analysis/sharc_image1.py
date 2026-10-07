import struct

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2", "rb").read()

print("bytes around 0x3370 (mix, after section 1 count=1937):")
for off in range(0x336c, 0x3390, 16):
    print(f"  {off:06x}: " + " ".join(f"{b:02x}" for b in mix[off:off + 16]))

# decode the pad word (offset 0x60C + 1937*6)
w = mix[0x60C + 1937 * 6: 0x60C + 1937 * 6 + 6]
print("pad word bytes:", w.hex())

# full address continuity check across all sections
UNIT = {0x01: 2, 0x02: 4, 0x03: 6, 0x07: 2, 0x08: 4, 0x09: 6, 0x0A: 6,
        0x0F: 8, 0x11: 8, 0x17: 2, 0x18: 4, 0x19: 6, 0x1A: 6,
        0x04: 4, 0x0B: 4, 0x14: 4, 0x05: 6, 0x0C: 6, 0x15: 6,
        0x06: 6, 0x0D: 6, 0x0E: 6, 0x16: 6, 0x10: 8, 0x12: 8,
        0x13: 2}


def sections(d):
    pos = 0x600
    out = []
    while pos + 12 <= len(d):
        tag, count, addr = struct.unpack_from("<III", d, pos)
        hdr = pos
        pos += 12
        if tag == 0:
            out.append((tag, count, addr, hdr, pos))
            break
        if tag not in UNIT:
            out.append((tag, count, addr, hdr, None))
            break
        data = pos
        size = count * UNIT[tag]
        if UNIT[tag] == 6:
            size = (size + 11) // 12 * 12
        pos += size
        while pos % 4:
            pos += 1
        out.append((tag, count, addr, hdr, data))
    return out


for name, d in (("mix", mix), ("fx", fx)):
    secs = sections(d)
    gaps = 0
    bad = 0
    for i in range(len(secs) - 1):
        tag, count, addr, hdr, data = secs[i]
        ntag, ncount, naddr, nhdr, ndata = secs[i + 1]
        if naddr != addr + count:
            bad += 1
            if bad <= 8:
                gap = naddr - (addr + count)
                print(f"  {name}: @0x{hdr:x} tag {tag:02x} end 0x{addr + count:x}"
                      f" -> next 0x{naddr:x} (delta {gap:+d})")
    print(f"{name}: {len(secs)} sections, {bad} discontinuities")
