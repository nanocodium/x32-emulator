#!/bin/sh
# usage: dm.sh ADDR,COUNT [extra args]  -> DM dump at end of replay window
cd /mnt/d/x32/emulator
a=$1; shift
./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s ${SETTLE:-0.02} --window-s 0.001 ${RXARG:---rx-only 0,A,0} --dump-mem $a "$@" 2>&1 |
  grep -E '^  [0-9a-f]{5}:'
