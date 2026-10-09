#!/bin/sh
# Rebuild the previous committed SHARC core (HEAD) out of tree and find the
# instruction that wrote CPSP1B (0xC4F) at runtime under the old decoder.
T=/mnt/c/Users/bagpu/AppData/Local/Temp/opencode/oldcore
G="git -c safe.directory=/mnt/d/x32 -C /mnt/d/x32"
mkdir -p $T/src/dsp
$G show HEAD:emulator/src/dsp/sharc_core.cpp > $T/src/dsp/sharc_core.cpp
$G show HEAD:emulator/src/dsp/sharc_core.h > $T/src/dsp/sharc_core.h
$G show HEAD:emulator/src/main.cpp > $T/src/main.cpp
cd $T || exit 1
cmake --build build -j4 2>&1 | grep -E ' error'
./build/x32emu dsp-run /mnt/d/x32/firmware/X32_Firmware_4.13.update \
  --member binary/mixdsp_image_48k_2 --steps 2300000 --sample-steps 5541 \
  --sport-log --trace --trace-from 2150000 > /mnt/d/x32/analysis/oldc4f.txt 2>&1
grep -n -B4 'CP SP1B <= 00000' /mnt/d/x32/analysis/oldc4f.txt | head -24
