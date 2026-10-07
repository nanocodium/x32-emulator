#!/bin/sh
cd /mnt/d/x32/emulator
X=./build/x32emu
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
$X dsp-run $F --member binary/mixdsp_image_48k_2 --steps 25000400 \
   --irq 17 --irq-at 25000000 --trace --trace-from 24999990 2>/dev/null > /tmp/mix_irq.trace
wc -l /tmp/mix_irq.trace
head -70 /tmp/mix_irq.trace
echo ...
tail -6 /tmp/mix_irq.trace
