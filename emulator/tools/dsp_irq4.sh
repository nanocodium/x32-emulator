#!/bin/sh
cd /mnt/d/x32/emulator
for m in mixdsp_image_48k_2 fxdsp_image_48k_2; do
  echo "== $m: periodic P6I every 100k steps from 30M, run to 90M"
  ./build/x32emu dsp-run /mnt/d/x32/firmware/X32_Firmware_4.13.update \
     --member binary/$m --steps 90000000 --irq 17 --irq-at 30000000 \
     --irq-period 100000 2>/dev/null | tail -2
done
