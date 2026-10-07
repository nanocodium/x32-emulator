#!/bin/sh
cd /mnt/d/x32/emulator
X=./build/x32emu
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
for m in mixdsp_image_48k_2 fxdsp_image_48k_2; do
  echo "== $m: IOP-space (<0x80000) writes, whole run incl. first P6I block"
  $X dsp-run $F --member binary/$m --steps 31000000 --irq 17 --irq-at 30000000 \
     --trace 2>/dev/null | grep -E 'DM = .*\(0x000[0-7]' | sort | uniq -c | head -40
done
