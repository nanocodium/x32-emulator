import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

data = open(r"D:\x32\analysis\prm.xml", encoding="utf-8", errors="replace").read()
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)
p = pages[448]
toks = [(float(a), float(b), float(c), float(d), t)
        for a, b, c, d, t in WORDS.findall(p)]
rows = {}
for x1, y1, x2, y2, t in toks:
    rows.setdefault(round(y1), []).append((x1, x2, t))


def colmap(header_y):
    cols = {int(t): (x1 + x2) / 2
            for x1, x2, t in rows[header_y] if t.isdigit()}
    return cols


# header 1: bits 47..23 at y=123
h1 = colmap(123)
c47, c23 = h1[47], h1[23]
step1 = (c23 - c47) / 24
print("row y=149 (Type 3a fields), mapped with 47..23 header:")
for x1, x2, t in sorted(rows[149]):
    b = 47 - ((x1 + x2) / 2 - c47) / step1
    print(f"  {t!r:8} bit {b:5.1f}")

# header 2: bits 22..0 at y=190
h2 = colmap(190)
print("header2 sample:", {k: round(v, 1) for k, v in list(h2.items())[:3]},
      "...", {k: round(v, 1) for k, v in list(h2.items())[-3:]})
c22, c0 = h2[22], h2[0]
step2 = (c0 - c22) / 22
print("row y=216 (COMPUTE), mapped with 22..0 header:")
for x1, x2, t in sorted(rows[216]):
    b = 22 - ((x1 + x2) / 2 - c22) / step2
    print(f"  {t!r:8} bit {b:5.1f}")
