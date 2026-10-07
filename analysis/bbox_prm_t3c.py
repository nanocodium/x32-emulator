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
        if "010" in names and "COND" in names and "UREG" in names:
            print(f"page {pi} y={y}: {' '.join(names)}")
            # find the nearest header row above with 47..23
            for y2 in sorted(rows):
                if y2 >= y:
                    break
                nums = [t for _, _, t in rows[y2] if t.isdigit()]
                if "47" in nums and len(nums) >= 20:
                    hdr = {int(t): (x1 + x2) / 2
                           for x1, x2, t in rows[y2] if t.isdigit()}
            if "47" in hdr and "23" in hdr:
                cx47, cx23 = hdr[47], hdr[23]
                step = (cx23 - cx47) / 24
                print("  header:", {k: round(v, 1) for k, v in hdr.items()})
                for x1, x2, t in sorted(row):
                    b = 47 - ((x1 + x2) / 2 - cx47) / step
                    print(f"    {t!r:10} bit {b:5.1f}")
            # rows below: compute row
            for y3 in sorted(rows):
                if y < y3 <= y + 40:
                    l3 = " ".join(t for _, _, t in sorted(rows[y3]))
                    if "COMPUTE" in l3 or "22" in l3:
                        print(f"  below y={y3}: {l3}")
                        # map COMPUTE token with a 22..0 header if present
                        nums3 = [t for _, _, t in rows[y3] if t.isdigit()]
                        if "22" in nums3 and "0" in nums3:
                            h3 = {int(t): (x1 + x2) / 2
                                  for x1, x2, t in rows[y3] if t.isdigit()}
                            cx22, cx0 = h3[22], h3[0]
                            step3 = (cx0 - cx22) / 22
                            for y4 in sorted(rows):
                                if y4 > y3:
                                    for x1, x2, t in rows[y4]:
                                        if t == "COMPUTE":
                                            b = 22 - ((x1 + x2) / 2 -
                                                      cx22) / step3
                                            print(f"    COMPUTE at bit {b:5.1f}"
                                                  f" center (span ~22-0)")
                                            break
                                    break
            break
    else:
        continue
    break
