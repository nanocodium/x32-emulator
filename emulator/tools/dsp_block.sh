#!/bin/sh
# Trace one SPORT-driven block of the mix image and summarize PCs.
cd /mnt/d/x32/emulator
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
M=${M:-mixdsp_image_48k_2}
FROM=${FROM:-15000000}
./build/x32emu dsp-run $F --member binary/$M --steps $((FROM+60000)) \
  --sample-steps 5541 --rx-tone --trace --trace-from $FROM > /mnt/d/x32/analysis/blk.txt 2>&1
grep -c '>>> interrupt' /mnt/d/x32/analysis/blk.txt
python3 /mnt/d/x32/analysis/blk_pcs.py 090000 090fff | head -8
