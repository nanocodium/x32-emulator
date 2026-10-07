#!/bin/sh
cd /mnt/d/x32/emulator
X=./build/x32emu
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
for m in mixdsp_image_48k_2 fxdsp_image_48k_2; do
  echo "== $m from reset vector"
  $X dsp-run $F --member binary/$m --steps 2000000 --trace 2>/dev/null > /tmp/$m.trace
  head -12 /tmp/$m.trace
  echo "   ..."
  tail -4 /tmp/$m.trace
done
