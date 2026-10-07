#!/bin/sh
cd /mnt/d/x32/emulator
X=./build/x32emu
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
for m in mixdsp_image_48k_2 fxdsp_image_48k_2; do
  echo "== $m: boot 30M steps, interrupt state"
  $X dsp-run $F --member binary/$m --steps 30000000 2>/dev/null | tail -2
done
