#!/bin/sh
# Dump Mix SPORT buffers after a replay with one input slot driven.
cd /mnt/d/x32/emulator || exit 1
for a in ${ADDRS:-b8580 b8780 b8000 b8200}; do
  ./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
    --settle-s 0.05 --window-s 0.01 --rx-only ${RX:-0,A,0} \
    --dump-mem $a,64 2>&1 | grep -E '^  b8'
  echo
done
