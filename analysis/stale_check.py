"""Check if captured TX values are stale LDR-image data (never CPU-written)."""
import struct

raw = open(r'D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2','rb').read()
vals = [0x16a09e66, 0x08483ee0, 0xe11722b9]
for v in vals:
    b = struct.pack('<I', v)
    idx = raw.find(b)
    print('%08x at image offset %s' % (v, hex(idx) if idx >= 0 else None))
print('image bytes:', len(raw))
