import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

data = open(r"D:\x32\analysis\instgrp1.xml", encoding="utf-8").read()
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)
ws = [(float(a), float(b), float(c), float(d), t)
      for a, b, c, d, t in WORDS.findall(pages[4])]
rows = {}
for x1, y1, x2, y2, t in ws:
    rows.setdefault(round(y1), []).append((x1, x2, t))
ys = sorted(rows)

hdr = None
for y in ys:
    toks = sorted(rows[y])
    nums = [t for _, _, t in toks if t.isdigit()]
    if "47" in nums and len(nums) >= 20:
        hdr = {int(t): (x1 + x2) / 2 for x1, x2, t in toks if t.isdigit()}
        hdr_y = y
        break
c47, c23 = hdr[47], hdr[23]
step = (c23 - c47) / 24
print(f"header y={hdr_y}")
for y in ys:
    if y <= hdr_y:
        continue
    toks = sorted(rows[y])
    if not toks:
        continue
    nums = [t for _, _, t in toks if t.isdigit()]
    if "22" in nums and y > hdr_y + 10:
        print(f"(second header at y={y})")
        break
    print(f"y={y}: {' '.join(t for _, _, t in toks)}")
    for x1, x2, t in toks:
        b = 47 - ((x1 + x2) / 2 - c47) / step
        print(f"   {t!r:14} bit {b:6.1f}")
