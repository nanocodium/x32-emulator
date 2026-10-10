#!/bin/sh
# Multitone on all slots; dump candidate CH1-input buffers to identify
# CH1's actual RX slot by frequency (slot k -> 200*(k+1) Hz).
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.02 --multitone \
  --dump-mem 99252,16 --dump-mem 99150,16 --dump-mem c0e54,8 \
  2>&1 | grep -E 'mem |^    [0-9a-f]{5}:' > /mnt/d/x32/analysis/slot_id.txt
cat /mnt/d/x32/analysis/slot_id.txt
