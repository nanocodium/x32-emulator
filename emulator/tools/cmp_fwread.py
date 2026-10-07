import hashlib

fw = open(r"D:\x32\emulator\run4\fwread_0.bin", "rb").read()
img = open(r"D:\x32\emulator\run\sd_core.img", "rb").read()
base = 0x600000
expected = img[base + 3194 * 512:base + 3194 * 512 + 512]

print("firmware md5:", hashlib.md5(fw).hexdigest())
print("expected md5:", hashlib.md5(expected).hexdigest())
print("stored entry hash:", "0891549c1c1bd8cfe03ec706d181b8a3")
print("fw == expected:", fw == expected)

print("fw[:64]    :", fw[:64])
print("expected[:64]:", expected[:64])

for i in range(512):
    if fw[i] != expected[i]:
        print(f"first diff at {i}: fw={fw[i]:#x} exp={expected[i]:#x}")
        break
else:
    print("no differences in first 512")
