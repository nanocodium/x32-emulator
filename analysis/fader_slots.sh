#!/bin/sh
# Fader-response test on two candidate input slots.
# W1 (pre-move, gain~1.0) vs W2 (post-move, gain~0.1): peek gains + dump post-fader buf.
cd /mnt/d/x32/emulator
for rx in "0,A,0" "3,B,3"; do
  n=$(echo $rx | tr -d ',')
  ./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
    --settle-s 0.05 --window-s 0.01 --rx-only $rx --freq 1000 \
    --peek e0ed3,c088e --dump-mem 999e2,8 \
    > /mnt/d/x32/analysis/fader_$n.txt 2>&1
  echo "== rx $rx done"
  grep -E 'DSP DM|unknown|error' /mnt/d/x32/analysis/fader_$n.txt | head -8
  grep -A10 'mem 999e2' /mnt/d/x32/analysis/fader_$n.txt | head -11
done
