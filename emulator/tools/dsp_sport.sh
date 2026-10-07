#!/bin/sh
# SPORT/DMA-driven run: no injected IRQs; P6I comes from SPORT0 DMA.
# SS = core instructions per 48 kHz sample (21371 @ 266 MHz ~ 5541).
cd /mnt/d/x32/emulator
cmake --build build 2>&1 | grep -E 'error' ; true
F=/mnt/d/x32/firmware/X32_Firmware_4.13.update
SS=${SS:-5541}
ST=${ST:-60000000}
for m in mixdsp_image_48k_2 fxdsp_image_48k_2; do
  ./build/x32emu dsp-run $F --member binary/$m --steps $ST --sample-steps $SS \
    $EXTRA 2>&1 | tail -40
done
