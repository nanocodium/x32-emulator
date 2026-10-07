import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

data = open(r"D:\x32\analysis\prm.xml", encoding="utf-8", errors="replace").read()
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)

for pi, p in enumerate(pages):
    toks = [(float(a), float(b), float(c), float(d), t)
            for a, b, c, d, t in WORDS.findall(p)]
    rows = {}
    for x1, y1, x2, y2, t in toks:
        rows.setdefault(round(y1), []).append((x1, x2, t))
    for y, row in sorted(rows.items()):
        toks2 = sorted(row)
        names = [t for _, _, t in toks2]
        if "1000" in names and "0001" in names and "Fn" in names:
            print(f"page {pi} y={y}: {' '.join(names)}")
            # print a window of rows +-5
            ys = sorted(rows)
            idx = ys.index(y)
            for yy in ys[max(0, idx - 8):idx + 40]:
                print(f"  y={yy}: {' '.join(t for _, _, t in sorted(rows[yy]))}")
            raise SystemExit
