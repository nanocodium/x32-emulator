import struct
import sys

path = sys.argv[1] if len(sys.argv) > 1 else r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2"
data = open(path, "rb").read()
print("size", len(data))

# print first 64 32-bit LE words
words = [struct.unpack_from("<I", data, i)[0] for i in range(0, min(len(data), 256), 4)]
for i, w in enumerate(words):
    print(f"{i:3d} @{i*4:#06x}: {w:08x}")

# find values that look like SHARC addresses (SDRAM 0x04xxxxxx or internal 0x0008-0x000Fxxxx)
print("\ncandidate address words:")
for i in range(0, len(data) - 4, 4):
    w = struct.unpack_from("<I", data, i)[0]
    if 0x04000000 <= w <= 0x04400000 or 0x00080000 <= w <= 0x000FFFFF:
        print(f"  @{i:#06x}: {w:08x}")
        if i > 0x400:
            break
