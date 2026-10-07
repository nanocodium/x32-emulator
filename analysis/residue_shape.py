import collections
exec(open(r"D:\x32\analysis\align_score.py").read().split("def score")[0])

for name, path in (("openx32", r"D:\x32\analysis\openx32\dsp1.ldr"),
                   ("stock mix", r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2"),
                   ("stock fx", r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2")):
    ws = code_words(path)
    groups = collections.defaultdict(list)
    for v in ws:
        if (v >> 45) & 7 not in (1, 2):
            continue
        f = v & 0x7FFFFF
        cu, op = (f >> 20) & 7, (f >> 12) & 0xFF
        if not documented(cu, op):
            groups[(cu, op)].append(f)
    print(f"== {name}: undocumented groups")
    for k, fs in sorted(groups.items(), key=lambda kv: -len(kv[1]))[:8]:
        distinct = collections.Counter(fs)
        zero_regs = sum(1 for f in fs if f & 0xFFF == 0)
        print(f"  CU={k[0]} op=0x{k[1]:02x}: n={len(fs)} distinct={len(distinct)}"
              f" regs==0: {zero_regs}  top={[hex(x) for x, _ in distinct.most_common(3)]}")
