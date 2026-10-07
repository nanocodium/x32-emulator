#!/bin/sh
cd /mnt/d/x32/emulator
X=./build/x32emu
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
M=binary/mixdsp_image_48k_2
for e in 0x90100 0x9011b; do
  $X dsp-run $F --member $M --entry $e --steps 20000 2>/dev/null | tail -2
done
$X dsp-run $F --member $M --entry 0x90300 --steps 200000 --trace 2>/dev/null | tail -4
$X dsp-run $F --member binary/fxdsp_image_48k_2 --steps 200000 --trace 2>/dev/null | tail -3
