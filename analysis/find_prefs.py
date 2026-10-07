import struct

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

s = b"Cannot load default preferences\x00"
i = 0
while True:
    j = img.find(s, i)
    if j < 0:
        break
    addr = base + j
    print(f"string at {addr:#x}")
    pat = struct.pack("<I", addr)
    k = 0
    while True:
        m = img.find(pat, k)
        if m < 0:
            break
        print(f"   literal at {base + m:#x}")
        k = m + 1
    i = j + 1

for probe in (b"Pfactory", b"default preferences", b"preferences"):
    j = img.find(probe)
    print(probe, "first at", hex(base + j) if j >= 0 else None)
