"""Dump full boot kernel words + FINAL payload words 0..5 / 0x30.."""
for name in ('mixdsp_image_48k_2', 'fxdsp_image_48k_2'):
    d = open(r'D:\x32\analysis\decrypted_413\binary\%s' % name, 'rb').read()
    print('==', name, 'kernel:')
    for i in list(range(0, 6)) + list(range(118, 150)):
        w = int.from_bytes(d[i * 6:i * 6 + 6], 'little')
        print('  k%03d: %012x' % (i, w))
    fin = d[len(d) - 0x600:]
    print('  FINAL payload @0x90000..:')
    for i in list(range(0, 8)) + list(range(0x30, 0x34)):
        w = int.from_bytes(fin[i * 6:i * 6 + 6], 'little')
        print('   %05x: %012x' % (0x90000 + i, w))
