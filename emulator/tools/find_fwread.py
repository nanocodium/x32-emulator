fw = open(r"D:\x32\emulator\run4\fwread_0.bin", "rb").read()
img = open(r"D:\x32\emulator\run\sd_core.img", "rb").read()

needle = fw[:32]
idx = img.find(needle)
print("first 32 bytes found in sd_core.img at:", hex(idx) if idx >= 0 else "NOT FOUND")

# scan all sectors for a match of the first 16 bytes
hits = 0
i = 0
while hits < 5:
    j = img.find(fw[:16], i)
    if j < 0:
        break
    print(f"16-byte match at {hex(j)} (sector {j//512})")
    i = j + 1
    hits += 1
if hits == 0:
    print("no 16-byte matches anywhere")

# also check base image
img2 = open(r"D:\x32\emulator\run\sd_base.img", "rb").read()
print("match in sd_base.img:", img2.find(needle))

# check run4 ram dump maybe
print("first 16 fw bytes:", fw[:16].hex())
