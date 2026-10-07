#!/bin/sh
# Boot, scan OSC parameter coverage.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4597,server,nowait \
    -serial file:osc_scan.log \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 35
python3 /mnt/d/x32/emulator/tools/osc_scan.py
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
