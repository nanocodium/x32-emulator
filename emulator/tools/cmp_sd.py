import hashlib

a = open(r"D:\x32\emulator\run\sd_native.img", "rb").read()
b = open(r"D:\x32\emulator\run\sd_py.img", "rb").read()

print("sizes:", len(a), len(b))
print("md5 native:", hashlib.md5(a).hexdigest())
print("md5 python:", hashlib.md5(b).hexdigest())

if a == b:
    print("IDENTICAL")
else:
    # locate first difference
    n = min(len(a), len(b))
    for i in range(n):
        if a[i] != b[i]:
            print(f"first diff at {i:#x} (sector {i // 512}): native={a[i]:#x} py={b[i]:#x}")
            break
    # compare partition 2 region only
    p2a = a[0x600000:0x600000 + 12 * 1024 * 1024]
    p2b = b[0x600000:0x600000 + 12 * 1024 * 1024]
    print("p2 identical:", p2a == p2b)
    if p2a != p2b:
        for i in range(len(p2a)):
            if p2a[i] != p2b[i]:
                print(f"p2 first diff at {i:#x} (sector {i // 512})")
                break
