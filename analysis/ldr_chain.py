import struct

for name in ("mixdsp_image_48k_2", "fxdsp_image_48k_2"):
    d = open(rf"D:\x32\analysis\decrypted_413\binary\{name}", "rb").read()
    print(f"\n=== {name} ({len(d)} bytes, {len(d)//4} words) ===")

    def w(o):
        return struct.unpack_from("<I", d, o)[0]

    for variant in ("tag,count,addr", "tag,addr,count"):
        o = 0x600
        blocks = []
        ok = True
        for _ in range(200):
            if o + 12 > len(d):
                break
            tag, a, b = w(o), w(o + 4), w(o + 8)
            if variant == "tag,count,addr":
                cnt, addr = a, b
            else:
                addr, cnt = a, b
            if tag > 0xFF or cnt > 0x40000:
                ok = False
                break
            body = o + 12
            end = body + cnt * 4
            if end > len(d):
                ok = False
                break
            blocks.append((tag, addr, cnt, body, end))
            if tag == 0:  # final?
                break
            o = end
        status = "OK" if ok else "broken"
        print(f"  variant [{variant}]: {status}, {len(blocks)} blocks, "
              f"end @{o:#x}/{len(d):#x}")
        if ok and blocks:
            for tag, addr, cnt, body, end in blocks[:20]:
                print(f"    tag={tag} addr={addr:#010x} count={cnt:#6x} body={body:#06x} end={end:#06x}")
            if len(blocks) > 20:
                print(f"    ... ({len(blocks)-20} more)")
        if ok and blocks:
            break
