import struct

VALID = set(range(0x1B))
ZERO = {0x01, 0x02, 0x03, 0x07, 0x08, 0x09, 0x0A, 0x0F, 0x11, 0x17, 0x18, 0x19, 0x1A}
NAMES = {
    0x00: "FINAL_INIT", 0x01: "ZERO_DM16", 0x02: "ZERO_DM32", 0x03: "ZERO_DM40",
    0x04: "INIT_DM16", 0x05: "INIT_DM32", 0x06: "INIT_DM40", 0x07: "ZERO_PM16",
    0x08: "ZERO_PM32", 0x09: "ZERO_PM40", 0x0A: "ZERO_PM48", 0x0B: "INIT_PM16",
    0x0C: "INIT_PM32", 0x0D: "INIT_PM40", 0x0E: "INIT_PM48", 0x0F: "ZERO_DM64",
    0x10: "INIT_DM64", 0x11: "ZERO_PM64", 0x12: "INIT_PM64", 0x13: "INIT_PM8_EXT",
    0x14: "INIT_PM16_EXT", 0x15: "INIT_PM32_EXT", 0x16: "INIT_PM48_EXT",
    0x17: "ZERO_PM8_EXT", 0x18: "ZERO_PM16_EXT", 0x19: "ZERO_PM32_EXT",
    0x1A: "ZERO_PM48_EXT",
}

d = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
n = len(d)
pos = 0x600
k = 0
while pos + 12 <= n and k < 40:
    tag, count, addr = struct.unpack_from("<3I", d, pos)
    if tag not in VALID:
        print("bad tag", hex(tag), "at", hex(pos))
        break
    print(f"  @{pos:#06x} {NAMES.get(tag, hex(tag)):12s} count={count:<7} addr={addr:#010x}")
    pos += 12
    if tag in ZERO:
        pass
    elif tag == 0:
        pos += 6
        while pos % 4:
            pos += 1
        break
    else:
        if tag == 0x05:
            cnt = count + (count & 1)
            pos += cnt * 6
        else:
            pos += count * 4
        while pos % 4:
            pos += 1
    k += 1
print("end pos", hex(pos), "of", hex(n))
