"""Show the FINAL_INIT section header words (just before the last 0x600 B)."""
import struct
for name in ('mixdsp_image_48k_2', 'fxdsp_image_48k_2'):
    d = open(r'D:\x32\analysis\decrypted_413\binary\%s' % name, 'rb').read()
    hdr = len(d) - 0x600 - 12
    t, c, a = struct.unpack_from('<3I', d, hdr)
    # PX = PM(0x90003): 48-bit word 3 = bytes 18..23 of block0 =
    # upper half of word 0x98004 (count) + all of word 0x98005 (addr)
    b = d[hdr + 4:hdr + 12]          # count(4) + addr(4) bytes
    w48 = int.from_bytes(b[2:8], 'little')
    print('%s FINAL hdr @%x: tag=%08x count=%08x addr=%08x -> '
          'PM(0x90003)=%012x' % (name, hdr, t, c, a, w48))
