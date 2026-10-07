import re
import sys

# Parse pdftotext -bbox XHTML: <word xMin=... yMin=... xMax=... yMax=...>text</word>
WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')


def load(path):
    pages = []
    cur = []
    for m in re.finditer(
            r'<page width="([\d.]+)" height="([\d.]+)">(.*?)</page>',
            open(path, encoding="utf-8").read(), re.S):
        words = [(float(a), float(b), float(c), float(d), t)
                 for a, b, c, d, t in WORDS.findall(m.group(3))]
        pages.append(words)
    return pages


def find_page(pages, needle, count=1):
    hits = []
    for i, ws in enumerate(pages):
        text = " ".join(w[4] for w in ws)
        if needle in text:
            hits.append(i)
    return hits


def show_around(pages, page_idx, needle, width=1400):
    ws = pages[page_idx]
    text = " ".join(w[4] for w in ws)
    pos = text.find(needle)
    print(f"page {page_idx}: context around {needle!r}:")
    print("   ", text[max(0, pos - 200):pos + 400].replace("\n", " "))


pages2 = load(r"D:\x32\analysis\instgrp2.xml")
hits = find_page(pages2, "Type 8 Opcode")
print("Type 8 pages:", hits)
if hits:
    p = pages2[hits[0]]
    # find the header line with 47..24 and dump tokens with x positions
    for i, (x1, y1, x2, y2, t) in enumerate(p):
        if t in ("47", "24", "23", "ADDR", "RELADDR", "COND", "J", "C", "I",
                 "B", "A", "000", "00110", "00111", "DO", "DATA", "UREG",
                 "TERM"):
            print(f"  {t!r:>8} x={x1:7.1f}-{x2:7.1f} y={y1:7.1f}")
