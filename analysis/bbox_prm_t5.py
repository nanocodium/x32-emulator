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
        names = [t for _, _, t in row]
        if "011" in names and "SRC" in names and "UREG" in names:
            print(f"page {pi} y={y}: {' '.join(names)}")
            # find header above
            hdr = None
            for y2 in sorted(rows):
                if y2 >= y:
                    break
                nums = [t for _, _, t in rows[y2] if t.isdigit()]
                if "47" in nums and len(nums) >= 20:
                    hdr = {int(t): (x1 + x2) / 2
                           for x1, x2, t in rows[y2] if t.isdigit()}
            if hdr and 47 in hdr and 23 in hdr:
                step = (hdr[23] - hdr[47]) / 24
                for x1, x2, t in sorted(row):
                    b = 47 - ((x1 + x2) / 2 - hdr[47]) / step
                    print(f"  {t!r:10} bit {b:5.1f}")
            raise SystemExit
