import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

pages = []
for m in re.finditer(
        r'<page width="([\d.]+)" height="([\d.]+)">(.*?)</page>',
        open(r"D:\x32\analysis\instgrp2.xml", encoding="utf-8").read(),
        re.S):
    pages.append([(float(a), float(b), float(c), float(d), t)
                  for a, b, c, d, t in WORDS.findall(m.group(3))])

p = pages[5]  # Type 8 page
print("tokens with y in 240-350 (first table block), sorted by x:")
for x1, y1, x2, y2, t in sorted(
        [w for w in p if 240 < w[1] < 350], key=lambda w: (w[1], w[0])):
    print(f"  y={y1:6.1f} x={x1:7.1f}-{x2:7.1f}  {t!r}")

# bit mapping: bit b center x = 116.4 + (47-b)*15.117
def bit(x):
    return 47 - (x - 116.4) / 15.117


print("\nbit centers:")
for x1, y1, x2, y2, t in sorted(
        [w for w in p if 240 < w[1] < 350], key=lambda w: w[0]):
    print(f"  {t!r:10} center x={(x1+x2)/2:7.1f} -> bit {bit((x1+x2)/2):5.1f}")
