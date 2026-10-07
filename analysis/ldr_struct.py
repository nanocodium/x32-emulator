import struct
import sys

path = sys.argv[1] if len(sys.argv) > 1 else r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2"
d = open(path, "rb").read()
print("size", len(d))


def w(off):
    return struct.unpack_from("<I", d, off)[0]


# hypothesis: at 0x20: w8 = count<<16 | something; next block at 0x20+8+count*4
for cnt in (w(0x20) >> 16, w(0x20) & 0xFFFF, w(0x24) >> 16, w(0x24) & 0xFFFF):
    nxt = 0x20 + 8 + cnt * 4
    if 0 < nxt < len(d) - 8:
        print(f"count={cnt:#x} -> next block @{nxt:#x}: {w(nxt):08x} {w(nxt+4):08x} {w(nxt+8):08x}")

# scan for repeated 3-word patterns (possible block headers)
print("\nrepeated words in first 0x400:")
from collections import Counter
c = Counter(w(o) for o in range(0, 0x400, 4))
for val, n in c.most_common(10):
    if n > 2:
        print(f"  {val:08x} x{n}")

# look at every 12 bytes from 0x6c (possible instruction group size)
print("\n12-byte groups from 0x6c:")
for o in range(0x6C, 0x6C + 12 * 8, 12):
    print(f"  @{o:#06x}: {d[o:o+12].hex(' ')}")

# look at tail 64 bytes
print("\ntail:")
print(" ".join(f"{b:02x}" for b in d[-64:]))
print("tail words:", " ".join(f"{w(len(d)-64+i*4):08x}" for i in range(16)))
