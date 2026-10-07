import collections

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2",
           "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2",
          "rb").read()
PERM = (0, 1, 3, 2, 4, 5)

impl = {0x00, 0x01, 0x02, 0x04, 0x05, 0x06, 0x08, 0x09, 0x20, 0x21, 0x22,
        0x25, 0x29, 0x2A, 0x30, 0x40, 0x41, 0x42, 0x43, 0x61, 0x62,
        0x80, 0x84, 0x88, 0x8C}
impl |= set(range(0x78, 0x80)) | set(range(0xB8, 0xC0)) | set(range(0xF8, 0x100))


def words(d, start, count):
    for i in range(count):
        w = d[start + i * 6: start + i * 6 + 6]
        yield int.from_bytes(bytes(w[p] for p in PERM), "little")


cnt = collections.Counter()
tot = 0
for d, start, count in ((mix, 0x60C, 1937), (fx, 0x60C, 820),
                        (fx, 0x195C, 2661)):
    for v in words(d, start, count):
        t3 = (v >> 45) & 7
        sub = (v >> 40) & 0x1F
        if t3 == 0 and sub in (0x01, 0x02):  # T2 / T6b: pure compute
            op = (v >> 16) & 0xFF
            cnt[op] += 1
            tot += 1
hit = sum(n for op, n in cnt.items() if op in impl)
print(f"pure-compute words (T2/T6b): {tot}")
print(f"opcode coverage: {hit}/{tot} = {hit / tot:.1%}")
print("remaining top unimplemented:")
for op, n in cnt.most_common(30):
    if op not in impl:
        print(f"  0x{op:02x} x{n}")
