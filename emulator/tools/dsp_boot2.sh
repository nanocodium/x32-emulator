#!/bin/sh
cd /mnt/d/x32/emulator
X=./build/x32emu
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
for m in mixdsp_image_48k_2 fxdsp_image_48k_2; do
  echo "== $m: last DO loops / calls before the clear loop"
  grep -E 'do x|t8 .*b=1|rts' /tmp/$m.trace | head -25
  echo "== $m: 30M steps"
  $X dsp-run $F --member binary/$m --steps 30000000 2>/dev/null | tail -2
done
