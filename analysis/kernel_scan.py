"""Scan the SHARC SPI-boot kernel (first 0x600 bytes) for IVT-patch logic."""
import sys

for name in ('mixdsp_image_48k_2', 'fxdsp_image_48k_2'):
    d = open(r'D:\x32\analysis\decrypted_413\binary\%s' % name, 'rb').read()
    k = d[:0x600]
    print('==', name)
    for i in range(0, 0x600, 6):
        w = int.from_bytes(k[i:i + 6], 'little')
        if not w:
            continue
        lo24 = w & 0xFFFFFF
        lo32 = w & 0xFFFFFFFF
        tag = []
        if lo24 in range(0x90000, 0x90100) or lo32 in range(0x98000, 0x98180):
            tag.append('IVT-ref')
        if (w >> 40) in (0x0B, 0x0A):
            tag.append('RTx')
        if (w >> 40) & 0xE0 == 0 and ((w >> 40) & 0x1F) in (0x10, 0x11, 0x12, 0x13):
            tag.append('T14 %s 0x%08x' % ('W' if (w >> 40) & 1 else 'R', lo32))
        if (w >> 40) == 0x0F:
            tag.append('IMM ureg%02x=0x%08x' % ((w >> 32) & 0x7F, lo32))
        if tag:
            print('  k%03d (byte %03x): %012x  %s' % (i // 6, i, w, ' '.join(tag)))
