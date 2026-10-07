import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')


def load(path):
    pages = []
    for m in re.finditer(
            r'<page width="([\d.]+)" height="([\d.]+)">(.*?)</page>',
            open(path, encoding="utf-8").read(), re.S):
        pages.append([(float(a), float(b), float(c), float(d), t)
                      for a, b, c, d, t in WORDS.findall(m.group(3))])
    return pages


def grid_map(toks, left_bit):
    # toks: sorted list of (x1, x2, t); left_bit is the bit number of the
    # leftmost numeric token; returns mapping fn given numeric columns.
    nums = [(int(t), (x1 + x2) / 2) for x1, x2, t in toks
            if t.isdigit() and int(t) == left_bit]
    return nums


def dump_page(pages, needle):
    for pi, ws in enumerate(pages):
        if needle not in " ".join(w[4] for w in ws):
            continue
        print(f"--- page {pi} ({needle}) ---")
        rows = {}
        for x1, y1, x2, y2, t in ws:
            rows.setdefault(round(y1), []).append((x1, x2, t))
        ys = sorted(rows)
        for idx, y in enumerate(ys):
            toks = sorted(rows[y])
            nums = [t for _, _, t in toks if t.isdigit()]
            if len(nums) >= 23 and '47' in nums:
                # first header 47..24
                cols = {int(t): (x1 + x2) / 2 for x1, x2, t in toks
                        if t.isdigit()}
                cx47, cx24 = cols[47], cols[24]
                step = (cx24 - cx47) / 23
                # find second header after this
                for idx2 in range(idx + 1, len(ys)):
                    toks2 = sorted(rows[ys[idx2]])
                    nums2 = [t for _, _, t in toks2 if t.isdigit()]
                    if len(nums2) >= 23 and '22' in nums2 and '0' in nums2:
                        cols2 = {int(t): (x1 + x2) / 2
                                 for x1, x2, t in toks2 if t.isdigit()}
                        cx22, cx0 = cols2[22], cols2[0]
                        step2 = (cx0 - cx22) / 22
                        print(f"  second header y={ys[idx2]}")
                        for y3 in ys[idx2 + 1:idx2 + 4]:
                            toks3 = sorted(rows[y3])
                            if not toks3:
                                continue
                            if any(t.isdigit() for _, _, t in toks3):
                                break
                            print(f"    y={y3}: " +
                                  " ".join(t for _, _, t in toks3))
                            for x1, x2, t in toks3:
                                b = 22 - ((x1 + x2) / 2 - cx22) / step2
                                print(f"      {t!r:12} bit {b:6.1f}")
                        break
                return
        return


p1 = load(r"D:\x32\analysis\instgrp1.xml")
dump_page(p1, "Type 1 Opcode")
