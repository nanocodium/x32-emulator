from collections import Counter
from pathlib import Path
import struct
import zlib

root = Path(r'D:\x32\emulator\run4')
data = (root / 'fb_f.bin').read_bytes()
print('bytes:', Counter(data[:480*1024]).most_common(24))
print('words:', Counter(struct.unpack('<%dH' % (480*512), data[:480*1024])).most_common(16))

def png(name, pixels, w=800, h=480):
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t+d) & 0xffffffff)
    scan = b''.join(b'\0' + pixels[y*w*3:(y+1)*w*3] for y in range(h))
    (root / name).write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w,h,8,2,0,0,0)) + chunk(b'IDAT',zlib.compress(scan)) + chunk(b'IEND',b''))

for fmt in ['rgb332', 'bgr233', 'gray']:
    out = bytearray()
    for y in range(480):
        for v in data[y*1024:y*1024+800]:
            if fmt == 'rgb332': out.extend(((v>>5)*255//7, ((v>>2)&7)*255//7, (v&3)*255//3))
            elif fmt == 'bgr233': out.extend(((v&7)*255//7, ((v>>3)&7)*255//7, (v>>6)*255//3))
            else: out.extend((v,v,v))
    png('panel_probe_'+fmt+'.png', out)
