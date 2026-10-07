#!/bin/sh
# Live demo: boot, capture BEFORE, change EQ over OSC, capture AFTER.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -vnc 0.0.0.0:0 \
    -monitor tcp:127.0.0.1:4602,server,nowait \
    -serial file:demo.log \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_native.img \
    -no-reboot >/dev/null 2>&1 &
sleep 40
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4602 "screendump demo_before.ppm" >/dev/null 2>&1
python3 /mnt/d/x32/emulator/tools/osc_eq_demo.py
sleep 3
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4602 "screendump demo_after.ppm" >/dev/null 2>&1
ls -la demo_before.ppm demo_after.ppm 2>/dev/null
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
