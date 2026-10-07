#!/bin/sh
cd /mnt/d/x32/emulator/run4 || exit 1
grep -aoE '[ -~]{4,}' ram.bin > /tmp/ram_ascii.txt
for pat in Cannot Boot boot FPGA fpga DSP dsp target.cpp resource style Notify ERROR error Loading missing; do
    echo "== $pat =="
    grep -a "$pat" /tmp/ram_ascii.txt | sort -u | head -12
done
