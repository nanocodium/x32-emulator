#!/bin/sh
# List smd.hu SHARC doc folders of interest.
echo "=== Applications Handbook ==="
curl -s "https://smd.hu/Data/Analog/DSP/SHARC/ADSP-21xxx%20Family%20Applications%20Handbook/" | grep -oE 'href="[^"]+"'
echo "=== Linker & Utilities Manual ==="
curl -s "https://smd.hu/Data/Analog/DSP/SHARC/Linker%20%26%20Utilities%20Manual/" | grep -oE 'href="[^"]+"'
echo "=== Datasheets ==="
curl -s "https://smd.hu/Data/Analog/DSP/SHARC/Datasheets/" | grep -oE 'href="[^"]+"' | head -30
