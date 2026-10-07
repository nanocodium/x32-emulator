#!/bin/sh
# Log DSP runtime traffic (first 400 words per image boot) for 60 s.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
X32_DSP_LOGTRAFFIC=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dsp_traffic_serial.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot > dsp_traffic.log 2>&1 &
sleep 60
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
wc -l dsp_traffic.log
head -60 dsp_traffic.log
