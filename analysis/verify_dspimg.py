import struct
import sys

path = sys.argv[1]
d = open(path, "rb").read()
magic, version, nseg = struct.unpack_from("<8sII", d, 0)
print(f"magic={magic!r} version={version} segments={nseg}")
pos = 16
segs = []
for i in range(nseg):
    addr, count, wb, ds = struct.unpack_from("<IIII", d, pos)
    pos += 16
    data = d[pos:pos + ds]
    pos += ds
    segs.append((addr, count, wb, data))
print(f"parsed {len(segs)} segments, consumed {pos} of {len(d)} bytes")
# first 48-bit code word at 0x90100
for addr, count, wb, data in segs:
    if wb == 6 and addr == 0x90100:
        w = int.from_bytes(data[:6], "little")
        print(f"first code word @0x90100: {w:012x} "
              f"(expect 0f7e00000261)")
        w1 = int.from_bytes(data[6:12], "little")
        print(f"second: {w1:012x}")
# first INIT32 at 0xE0000
for addr, count, wb, data in segs:
    if wb == 4 and addr == 0xE0000:
        for k in range(4):
            v = int.from_bytes(data[k * 4:k * 4 + 4], "little")
            f = struct.unpack("<f", data[k * 4:k * 4 + 4])[0]
            print(f"  INIT32 @0xE0000+{k}: {v:08x} ({f})")
        break
