#!/bin/sh
cd /mnt/d/x32/analysis
base='http://smd.hu/Data/Analog/DSP/SHARC/ADSP-21160%20Hardware%20Reference/'
curl -sL -o computat.pdf "$base"computat.pdf
printf 'pdf %s\n' "$(wc -c < computat.pdf)"
pdftotext -layout computat.pdf computat.txt
printf 'txt %s\n' "$(wc -c < computat.txt)"
grep -n 'COMPUTE\|OPCODE\|OP Code\|opcode field\|RX\b' computat.txt | head -30
