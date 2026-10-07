#!/usr/bin/env python3
"""Estimate the framebuffer row stride by autocorrelation."""
import sys

data = open(sys.argv[1] if len(sys.argv) > 1 else "fb_f.bin", "rb").read()
N = len(data)

best = []
for stride in range(320, 8193, 2):
    score = 0
    count = 0
    # sample 4000 positions spread across the buffer
    for i in range(0, N - stride, max(1, N // 4000)):
        a = data[i]
        b = data[i + stride]
        score += abs(a - b)
        count += 1
    if count:
        best.append((score / count, stride))

best.sort()
print("best strides (lowest mean abs diff):")
for s, stride in best[:20]:
    print(f"  stride={stride} ({stride/2:.1f} px @16bpp, {stride/3:.1f} px @24)  score={s:.3f}")
