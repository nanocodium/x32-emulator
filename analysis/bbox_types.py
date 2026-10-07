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


def dump_block(pages, needle, nxt=None):
    for pi, ws in enumerate(pages):
        text = " ".join(w[4] for w in ws)
        if needle not in text:
            continue
        print(f"--- page {pi} ({needle!r}) ---")
        # locate header row (topmost row containing '47' '46' ... '24')
        rows = {}
        for x1, y1, x2, y2, t in ws:
            rows.setdefault(round(y1, 0), []).append((x1, x2, t))
        ys = sorted(rows)
        for y in ys:
            toks = sorted(rows[y])
            line = " ".join(t for _, _, t in toks)
            if any(t == '47' for _, _, t in toks):
                # print bit columns mapping
                cols = {t: (x1 + x2) / 2 for x1, x2, t in toks if t.isdigit()}
                if len(cols) >= 20:
                    pts = sorted(cols.items(), key=lambda kv: kv[1])
                    print("header bits:", " ".join(
                        f"{b}@{x:.0f}" for b, x in pts))
                    cx = {b: x for b, x in pts}
                    # bit spacing from 47 and 24
                    if '47' in cx and '24' in cx:
                        step = (cx['24'] - cx['47']) / 23
                        for x1, x2, t in toks:
                            if not t.isdigit():
                                b = 47 - ((x1 + x2) / 2 - cx['47']) / step
                                print(f"   {t!r:10} -> bit {b:5.1f}")
                else:
                    print("(short header)", line)
        if nxt:
            break


pages3 = load(r"D:\x32\analysis\instgrp3.xml")
# find Type 14 Opcode page
for pi, ws in enumerate(pages3):
    text = " ".join(w[4] for w in ws)
    if "Type 14 Opcode" in text:
        print(f"Type 14 opcode on page {pi}")
        dump_block([pages3[pi]], "Type 14 Opcode")
        break

for pi, ws in enumerate(pages3):
    text = " ".join(w[4] for w in ws)
    if "Type 17 Opcode" in text:
        print(f"\nType 17 opcode on page {pi}")
        dump_block([pages3[pi]], "Type 17 Opcode")
        break

pages4 = load(r"D:\x32\analysis\instgrp4.xml")
for pi, ws in enumerate(pages4):
    text = " ".join(w[4] for w in ws)
    if "Type 18 Opcode" in text:
        print(f"\nType 18 opcode on page {pi}")
        dump_block([pages4[pi]], "Type 18 Opcode")
        break
