#!/bin/sh
cd /mnt/d/x32/emulator
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
for m in mixdsp_image_48k_2 fxdsp_image_48k_2; do
  echo "== $m"
  ./build/x32emu dsp-run $F --member binary/$m --steps 31000000 --irq 17 \
    --irq-at 30000000 --trace 2>/dev/null \
    | grep -E 'DM = .*\(0x0000(0[48]4|0c4|484|20|24)[0-9a-f]\)|DM = .*\(0x00000[048c]0[0-9a-f]\)|DM = .*\(0x000048[0-9a-f][0-9a-f]\)' \
    | sed 's/  *\[g=.*//' | awk '{print $3,$4,$5,$6,$7,$8}' | sort -u | head -60
done
