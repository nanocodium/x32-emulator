import re

data = open(r"D:\x32\analysis\summary.xml", encoding="utf-8").read()
print("xml size", len(data))
WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)
print("pages", len(pages))
hits = 0
for i, p in enumerate(pages):
    ws = WORDS.findall(p)
    text = " ".join(w[4] for w in ws)
    if "DREG" in text and "COMPUTE" in text:
        hits += 1
        if hits <= 5:
            print(i, text[:120])
print("pages with DREG+COMPUTE:", hits)
