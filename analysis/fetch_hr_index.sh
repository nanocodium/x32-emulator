#!/bin/sh
cd /tmp
curl -sL -o hr_index.html 'http://smd.hu/Data/Analog/DSP/SHARC/ADSP-21160%20Hardware%20Reference/'
cat hr_index.html | grep -o 'href="[^"]*"' | head -40
