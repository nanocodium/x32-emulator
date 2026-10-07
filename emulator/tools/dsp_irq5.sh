#!/bin/sh
cd /mnt/d/x32/emulator
./build/x32emu dsp-run /mnt/d/x32/firmware/X32_Firmware_4.13.update \
   --member binary/fxdsp_image_48k_2 --steps 40000000 --irq 17 --irq-at 30000000 \
   --irq-period 100000 2>/dev/null | tail -2
