import struct

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()

off = 0x600
for n in range(20):
    tag, count, addr = struct.unpack_from("<III", mix, off)
    print(f"  sec{n}: tag={tag:02x} count={count} addr=0x{addr:x} hdr@{off:x}")
    off += 12
    unit = {0x01: 0, 0x02: 0, 0x04: 4, 0x05: 6}.get(tag)
    if tag == 0x00 or unit is None:
        break
    off += count * unit
print(f"total file size {len(mix):x}")
