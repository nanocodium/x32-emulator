import sys

d = open(sys.argv[1], "rb").read()
nz = sum(1 for b in d if b)
print(f"{sys.argv[1]}: size={len(d)} nonzero={nz} ({100.0 * nz / len(d):.2f}%)")
words = [int.from_bytes(d[i:i + 2], "little") for i in range(0, min(len(d), 64), 2)]
print("  first 32 x u16:", [hex(w) for w in words])
