#!/bin/sh
cd /mnt/d/x32/emulator
X=./build/x32emu
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
for m in mixdsp_image_48k_2 fxdsp_image_48k_2; do
  echo "== $m: P6I at 30M, run to 120M"
  $X dsp-run $F --member binary/$m --steps 120000000 --irq 17 --irq-at 30000000 \
     --trace --trace-from 119999980 2>/dev/null | tail -24
done
