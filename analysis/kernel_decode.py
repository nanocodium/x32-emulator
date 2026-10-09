"""Field-decode the kernel final-init words per PRM layouts."""
W = {127: 0x023e003009bb, 130: 0x70be858219c0, 131: 0x0e0000ffff81,
     136: 0x170200000000, 143: 0x008000000000, 118: 0x70be36800000,
     120: 0x51bef5800000}
for k, w in sorted(W.items()):
    top3 = (w >> 45) & 7
    sub5 = (w >> 40) & 0x1F
    print('k%03d %012x top3=%d sub5=%02x' % (k, w, top3, sub5))
    if top3 == 3 and (w >> 44) & 1:
        src = (((w >> 38) & 0x1F) << 2) | ((w >> 31) & 3)
        dst = (w >> 23) & 0x7F
        cond = (w >> 33) & 0x1F
        print('   T5a: ureg%02x -> ureg%02x cond=%02x compute=%06x' % (
            src, dst, cond, w & 0x7FFFFF))
    if top3 == 2:
        print('   T3: U=%d I=%d M=%d cond=%02x G=%d D=%d L=%d ureg=%02x '
              'compute=%06x' % ((w >> 44) & 1, (w >> 41) & 7, (w >> 38) & 7,
                                (w >> 33) & 0x1F, (w >> 32) & 1,
                                (w >> 31) & 1, (w >> 30) & 1, (w >> 23) & 0x7F,
                                w & 0x7FFFFF))
    if top3 == 0 and sub5 == 0x0E:
        print('   sub 0x0E: ureg=%02x data=%08x' % ((w >> 32) & 0x7F,
                                                    w & 0xFFFFFFFF))
    if top3 == 0 and sub5 == 0x17:
        print('   T20 bits39-32=%02x' % ((w >> 32) & 0xFF))
