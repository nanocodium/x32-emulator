#!/usr/bin/env python3
"""Decode the X32 ARM->DSP CSPI1 runtime stream (FIQ engine protocol).

Frame (reverse engineered from the ARM FIQ engine at 0x800000D4):
    write: FEDCBA98, HDR(bit30=1), COUNT, payload[COUNT]
    read : FEDCBA98, HDR(bit30=0), COUNT, 1, dummies (8,7,..) in 8-bursts
HDR bits 19-0 = DSP address. Write payloads escape 0xFEDCBA98 as
0xFEDCBA97.
Usage: decode_dsp_stream.py <qemu log with 'DSP word' lines>
"""
import collections
import sys

MAGIC = 0xFEDCBA98
words = [int(l.split(':')[1], 16) for l in open(sys.argv[1]) if 'DSP word' in l]
# start after the last boot handshake (magic,0009800C,2,0,0,0)
start = 0
for i in range(len(words) - 5):
    if words[i] == MAGIC and words[i + 1:i + 6] == [0x0009800C, 2, 0, 0, 0]:
        start = i + 6
rt = words[start:]
frames = []
i = 0
while i < len(rt):
    if rt[i] != MAGIC or i + 2 >= len(rt):
        i += 1
        continue
    hdr, cnt = rt[i + 1], rt[i + 2]
    read = not (hdr & (1 << 30))
    j = i + 3 + (1 if read else 0)
    payload = rt[j:j + cnt]
    frames.append((hdr, cnt, read, payload))
    i = j + cnt

print('runtime words: %d, frames: %d' % (len(rt), len(frames)))
seen = collections.OrderedDict()
for hdr, cnt, read, payload in frames:
    key = (hdr & 0xFFFFF, read, cnt)
    seen.setdefault(key, []).append(payload)
print('distinct (addr, dir, count): %d' % len(seen))
for (addr, read, cnt), pls in seen.items():
    p0 = pls[-1]
    head = ' '.join('%08x' % w for w in p0[:6])
    print('  %s 0x%05x x%-4d n=%-4d last=[%s%s]' % (
        'RD' if read else 'WR', addr, cnt, len(pls), head,
        ' ...' if len(p0) > 6 else ''))
