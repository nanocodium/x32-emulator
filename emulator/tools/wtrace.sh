#!/bin/sh
# Storage-level write trace of a DM range during the fader replay.
# usage: RANGE=99cc0,99d40,N sh wtrace.sh > out
cd /mnt/d/x32/emulator || exit 1
./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s ${SETTLE:-0.02} --window-s ${WIN:-0.002} --rx-only 0,A,0 \
  --wtrace ${RANGE:-99cc0,99d40,200000} 2>&1 | grep '^WT'
