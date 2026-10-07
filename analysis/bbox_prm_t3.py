import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

data = open(r"D:\x32\analysis\prm.xml", encoding="utf-8", errors="replace").read()
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)
print("pages:", len(pages))

target = None
for pi, p in enumerate(pages):
    ws = WORDS.findall(p)
    text = " ".join(w[4] for w in ws)
    if "Type 3a" in text and "COND" in text and "UREG" in text:
        target = pi
        print("Type 3a page:", pi)
        toks = [(float(a), float(b), float(c), float(d), t)
                for a, b, c, d, t in ws]
        rows = {}
        for x1, y1, x2, y2, t in toks:
            rows.setdefault(round(y1), []).append((x1, x2, t))
        ys = sorted(rows)
        for y in ys:
            toks2 = sorted(rows[y])
            line = " ".join(t for _, _, t in toks2)
            if not line.strip():
                continue
            nums = [t for _, _, t in toks2 if t.isdigit()]
            if len(nums) >= 20 and "47" in nums:
                cols = {int(t): (x1 + x2) / 2 for x1, x2, t in toks2
                        if t.isdigit()}
                for y2 in ys:
                    if y2 <= y or y2 > y + 40:
                        continue
                    toks3 = sorted(rows[y2]) if y2 in rows else []
                    l3 = " ".join(t for _, _, t in toks3)
                    if "010" in l3 and "COND" in l3:
                        print(f"  row y={y2}: {l3}")
                        # map using header nums if consistent
                        if "47" in nums and "23" in nums:
                            cx47 = cols[47]
                            cx23 = cols[23]
                            step = (cx23 - cx47) / 24
                            for x1, x2, t in toks3:
                                b = 47 - ((x1 + x2) / 2 - cx47) / step
                                print(f"    {t!r:12} bit {b:5.1f}")
                        break
        break
