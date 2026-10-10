#!/bin/sh
# Dump key buffers pre-fader-move (mark 30s) vs post-move (mark 70s).
cd /mnt/d/x32/emulator
for m in 30000 70000; do
  ./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms $m \
    --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
    --dump-mem 999e8,16 --dump-mem c0e54,8 --dump-mem e0ed1,8 --dump-mem c088c,8 \
    2>&1 | grep -E 'mem |^    [0-9a-f]{5}:' > /mnt/d/x32/analysis/mem_$m.txt
  echo "== mark $m done =="
done
python3 -c "
for m in (30000, 70000):
    print('===== mark', m)
    print(open('/mnt/d/x32/analysis/mem_%d.txt' % m).read())
"
