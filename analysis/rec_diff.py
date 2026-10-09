"""Find DSP memory words whose value changes over a recorded CSPI1 stream.

Decodes the FIQ-engine frames per chip select (write frames only), keeps a
shadow of every DSP address written, and reports every address whose value
changed after the first full pass, with timestamps.
"""
import struct
import sys

MAGIC = 0xFEDCBA98
path, want_cs = sys.argv[1], sys.argv[2]
rows = []
for line in open(path):
    t, cs, w, rep = line.split()
    if cs == want_cs:
        rows.append((int(t), int(w, 16)))
# skip the boot image + verify frame (last handshake)
start = 0
for i in range(len(rows) - 5):
    if rows[i][1] == MAGIC and [r[1] for r in rows[i + 1:i + 6]] == [
            0x0009800C, 2, 0, 0, 0]:
        start = i + 6
rows = rows[start:]
shadow = {}
changes = []
i = 0
frames = 0
while i < len(rows):
    if rows[i][1] != MAGIC or i + 2 >= len(rows):
        i += 1
        continue
    hdr, cnt = rows[i + 1][1], rows[i + 2][1]
    write = bool(hdr & (1 << 30))
    j = i + 3 + (0 if write else 1)
    if write:
        base = hdr & 0xFFFFF
        for k in range(cnt):
            if j + k >= len(rows):
                break
            t, v = rows[j + k]
            a = base + k
            if v == 0xFEDCBA97:
                v = MAGIC  # un-escape
            old = shadow.get(a)
            if old is not None and old != v:
                changes.append((t, a, old, v))
            shadow[a] = v
    frames += 1
    i = j + cnt


def f(v):
    return struct.unpack('<f', struct.pack('<I', v))[0]


print('frames decoded: %d, distinct addresses: %d, value changes: %d' % (
    frames, len(shadow), len(changes)))
seen = set()
for t, a, old, v in changes:
    key = (a, old, v)
    if key in seen:
        continue
    seen.add(key)
    print('  t=%10.3f ms  addr %05x: %08x (%g) -> %08x (%g)' % (
        t / 1e6, a, old, f(old), v, f(v)))
    if len(seen) > 60:
        print('  ...')
        break
