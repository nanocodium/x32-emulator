import struct
import zlib

b = open(r"D:\x32\emulator\run\sd.img", "rb").read()
off = 0x04F00000
blob = b[off:off + 0x400]
print("blob len", len(blob))

magic = blob[0:0x30].split(b"\x00")[0].decode("ascii", "replace")
u30, u34, u38, u3c = struct.unpack_from("<IIII", blob, 0x30)
print(f"magic={magic!r}")
print(f"header: +0x30={u30} +0x34={u34} +0x38={u38:#x} +0x3c={u3c:#x}")

for i in range(12):
    base = 0x40 + i * 0x40
    e = blob[base:base + 0x40]
    if len(e) < 0x40:
        print("short entry at", i)
        break
    name = e[0:0x30].split(b"\x00")[0].decode("ascii", "replace")
    if name == "":
        break
    h0, h1, u32a, u32b = struct.unpack_from("<HHII", e, 0x30)
    print(f"entry {i:2d}: name={name!r:16s} h0={h0:#06x} h1={h1:#06x} u32a={u32a:#010x} u32b={u32b:#010x}")

for start, end, tag in ((0x40, 0x400, "entries+pad"), (0x00, 0x3C, "magic..crc"), (0x00, 0x3C + 4, "incl crc")):
    crc = zlib.crc32(blob[start:end]) & 0xFFFFFFFF
    print(f"crc32({tag})={crc:#010x}")
