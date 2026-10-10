#!/bin/sh
# Which DSP PCs write the given DM addresses during a replay.
cd /mnt/d/x32/emulator || exit 1
for a in ${ADDRS:-b8782 b8783 b8786 b878a b87be}; do
  ./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
    --settle-s 0.02 --window-s 0.005 --rx-only 0,A,0 --watch-wr $a 2>&1 |
    grep watch-wr
done
