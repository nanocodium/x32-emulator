import struct

img = open(r"D:\x32\emulator\run4\fm.bin", "rb").read()
base = 0x80160000
print("len", hex(len(img)))

objects = {
    0x801A7B20: "obj_B",
    0x801A7B48: "obj_A",
    0x801A7B70: "FM",
    0x801A7E04: "obj_C",
    0x801A7E88: "obj_D",
}
for addr, name in objects.items():
    off = addr - base
    vt = struct.unpack_from("<I", img, off)[0]
    extra = struct.unpack_from("<4I", img, off + 0x10)[0]
    print(f"{name} @ {addr:#x}: vtable={vt:#010x} +0x10=0x{extra:08x}")

print()
print("FM+0x00..0x40:")
off = 0x801A7B70 - base
for i in range(0, 0x40, 4):
    print(f"  +{i:#04x}: {struct.unpack_from('<I', img, off + i)[0]:#010x}")

print()
print("candidate vtables in image:")
for vt, name in ((0x8015EF38, "FB core vtable"), (0x8015F530, "obj_D vt"),
                 (0x8015EE8C, "obj_C vt"), (0x80161204, "obj_B vt"),
                 (0x80161264, "obj_A vt")):
    if base <= vt < base + len(img):
        w0 = struct.unpack_from("<I", img, vt - base)[0]
        print(f"  {name} @ {vt:#x}: first slot {w0:#010x}")
