"""Map logged CSPI1 words (MSB-first as received by x32-dsp) to LDR bytes."""
import struct
import sys

log = sys.argv[1]
words = [int(l.split(':')[1], 16) for l in open(log) if 'DSP word' in l]
for name, off in (('fxdsp_image_48k_2', None), ('mixdsp_image_48k_2', None)):
    d = open('/mnt/d/x32/analysis/decrypted_413/binary/%s' % name, 'rb').read()
    n = len(d) // 4
    le = list(struct.unpack('<%dI' % n, d[:n * 4]))
    be = list(struct.unpack('>%dI' % n, d[:n * 4]))
    rev = [int('{:032b}'.format(w)[::-1], 2) for w in le]
    revbytes = []
    for i in range(n):
        b = bytes(int('{:08b}'.format(x)[::-1], 2) for x in d[i * 4:i * 4 + 4])
        revbytes.append(struct.unpack('>I', b)[0])
    for tag, seq in (('LE', le), ('BE', be), ('bitrev32(LE)', rev),
                     ('bitrev-bytes BE', revbytes)):
        # find seq[:6] inside words
        key = seq[:6]
        for i in range(len(words) - 6):
            if words[i:i + 6] == key:
                match = sum(1 for a, b in zip(words[i:i + n], seq) if a == b)
                print('%s: %s matches at word %d (%d/%d words equal)' % (
                    name, tag, i, match, n))
                break
