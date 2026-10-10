#!/bin/sh
# Full-block dumps under multitone for slot mapping.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
  --settle-s 0.05 --window-s 0.02 --multitone \
  --dump-mem 99252,64 --dump-mem 99152,64 --dump-mem 999e2,16 \
  --dump-mem c0e54,16 --dump-mem b8000,16 \
  2>&1 | grep -E 'mem |^    [0-9a-f]{5}:' > /mnt/d/x32/analysis/slotmap.txt
python3 /mnt/d/x32/analysis/goertzel.py /mnt/d/x32/analysis/slotmap.txt
