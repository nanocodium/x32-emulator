import collections

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2",
           "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2",
          "rb").read()
PERM = (0, 1, 3, 2, 4, 5)


def words(d, start, count):
    for i in range(count):
        w = d[start + i * 6: start + i * 6 + 6]
        yield int.from_bytes(bytes(w[p] for p in PERM), "little")


cnt = collections.Counter()
for d, start, count in ((mix, 0x60C, 1937), (fx, 0x60C, 820),
                        (fx, 0x195C, 2661)):
    for v in words(d, start, count):
        t3 = (v >> 45) & 7
        if t3 in (1, 2):  # T1, T3a: compute field at 22-0
            cu = (v >> 20) & 7
            op = (v >> 12) & 0xFF
            cnt[(cu, op)] += 1
        elif t3 == 0 and ((v >> 40) & 0x1F) in (1, 2):  # T2/T6b
            cu = (v >> 20) & 7
            op = (v >> 12) & 0xFF
            cnt[(cu, op)] += 1

print("top (CU, OPCODE) pairs across compute-class words:")
for (cu, op), n in cnt.most_common(30):
    print(f"  CU={cu:03b} op=0x{op:02x}  x{n}")
print()
print("unknown-to-current-impl opcodes (cu==0, not in alu list):")
alu = {0x00, 0x01, 0x02, 0x05, 0x06, 0x09, 0x21, 0x22, 0x25, 0x26, 0x29,
       0x2A, 0x30, 0x40, 0x41, 0x42, 0x43, 0x61, 0x62, 0x81, 0x82, 0x89,
       0x91, 0x92, 0xA1, 0xA2, 0xB0, 0xE1, 0xE2, 0xC9, 0xCA}
tot = sum(cnt.values())
hit = sum(n for (cu, op), n in cnt.items() if cu == 0 and op in alu)
print(f"  coverage: {hit}/{tot} = {hit / tot:.1%}")
for (cu, op), n in sorted(cnt.items(), key=lambda kv: -kv[1]):
    if cu == 0 and op not in alu and n > 20:
        print(f"  CU=0 op=0x{op:02x} x{n}")
