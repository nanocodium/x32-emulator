import struct

INIT = {0x04, 0x05, 0x06, 0x0B, 0x0C, 0x0D, 0x0E, 0x10, 0x12, 0x13, 0x14, 0x15, 0x16}
ZERO = {0x01, 0x02, 0x03, 0x07, 0x08, 0x09, 0x0A, 0x0F, 0x11, 0x17, 0x18, 0x19, 0x1A}
FINAL = 0x00
VALID = INIT | ZERO | {FINAL}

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


def parse(path, start=0x600):
    d = open(path, "rb").read()
    n = len(d)
    pos = start
    sections = []
    while pos + 12 <= n:
        tag, count, addr = struct.unpack_from("<3I", d, pos)
        if tag not in VALID:
            return sections, pos, f"bad tag {tag:#x}"
        sections.append((pos, tag, count, addr))
        pos += 12
        if tag in INIT:
            pos += count * 6
        elif tag == FINAL:
            pos += 6
        # skip zero padding up to 8 bytes to reach the next 4-aligned header
        guard = 0
        while pos % 4 and guard < 4:
            pos += 1
            guard += 1
        # an extra zero word may pad 48-bit data to 8-byte alignment
        if pos + 8 <= n:
            w = struct.unpack_from("<I", d, pos)[0]
            nxt = struct.unpack_from("<I", d, pos + 4)[0]
            if w == 0 and nxt in VALID and pos % 8:
                pos += 4
        if tag == FINAL:
            break
    return sections, pos, None


for name in ("mixdsp_image_48k_2", "fxdsp_image_48k_2"):
    path = rf"D:\x32\analysis\decrypted_413\binary\{name}"
    d = open(path, "rb").read()
    secs, end, err = parse(path)
    print(f"=== {name} ({len(d)} bytes) sections={len(secs)} end={end:#x} err={err}")
    for pos, tag, count, addr in secs:
        kind = NAMES.get(tag, "?")
        extra = f" count={count} addr={addr:#010x}" if tag in INIT else (
            f" count={count} addr={addr:#010x}" if tag in ZERO else "")
        print(f"   @{pos:#06x} {kind:14s}{extra}")
