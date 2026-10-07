#!/usr/bin/env python3
"""Analyze a DSP traffic log: locate real handshakes and show what follows."""
import sys

path = sys.argv[1] if len(sys.argv) > 1 else r"D:\x32\emulator\run4\dsp_traffic.log"
words = []
for line in open(path):
    if "DSP word" in line:
        words.append(int(line.split(":")[1].strip(), 16))

print("total words:", len(words))
magic = 0xFEDCBA98
expect = [0x0009800C, 2, 0, 0, 0]
hits = []
i = 0
while i < len(words) - 5:
    if words[i] == magic and words[i + 1:i + 6] == expect:
        hits.append(i)
        i += 6
    else:
        i += 1
print("handshake sequences at word indices:", hits)

if hits:
    root = hits[-1]
    print(f"last handshake at {root}; words after it: {len(words) - root - 6}")
    tail = words[root + 6:root + 6 + 200]
    for j, w in enumerate(tail):
        print(f"  rt {j}: {w:08x}")
