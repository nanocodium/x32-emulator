#!/bin/sh
cd /tmp
curl -sL -o dsp_index.html 'http://smd.hu/Data/Analog/DSP/'
grep -o 'href="[^"]*"' dsp_index.html | head -40
