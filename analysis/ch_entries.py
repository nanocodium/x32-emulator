#!/usr/bin/env python3
"""Per-channel strip table entries (e0e32 + 5/channel) from a rec file."""
import sys


def frames(path, cs=0):
    MAGIC = 0xFEDCBA98
    words = []
    with open(path) as f:
        for ln in f:
            p = ln.split()
            if len(p) < 4 or int(p[1]) != cs:
                continue
            words.append(int(p[2], 16))
    hits = [i for i in range(len(words)-5)
            if words[i] == MAGIC and words[i+1:i+6] == [0x0009800C, 2, 0, 0, 0]]
    start = hits[-1]+6
    out = {}
    i = start
    while i < len(words):
        if words[i] != MAGIC or i+2 >= len(words):
            i += 1
            continue
        hdr, cnt = words[i+1], words[i+2]
        read = not (hdr & (1 << 30))
        j = i+3+(1 if read else 0)
        if not read:
            for k in range(cnt):
                out[(hdr & 0xFFFFF)+k] = words[j+k]
        i = j+cnt
    return out


flat = frames(sys.argv[1] if len(sys.argv) > 1 else
              '/mnt/d/x32/emulator/run4/rec_routed.txt')
NULLS = (0x99ccc, 0x99cdb, 0x99cdc)
print('ch: e0e32+5k entries [R0 I15 I8 I14 +1]')
for ch in range(16):
    base = 0xe0e32 + 5*ch
    vals = [flat.get(base+k) for k in range(5)]
    tags = []
    for v in vals:
        if v is None:
            tags.append('?')
        elif v in NULLS:
            tags.append('null')
        elif v == 0:
            tags.append('0')
        else:
            tags.append('REAL')
    print('ch%02d @%05x: %s  %s' % (ch+1, base,
          ' '.join('%06x' % v if v is not None else '?'*6 for v in vals),
          ' '.join(tags)))
