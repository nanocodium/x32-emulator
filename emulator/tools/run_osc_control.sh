#!/bin/sh
# Probe + control over OSC, then capture the GUI to show feedback.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -vnc 0.0.0.0:0 \
    -monitor tcp:127.0.0.1:4594,server,nowait \
    -serial file:osc_ctl.log \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 35
python3 /mnt/d/x32/emulator/tools/osc_control_test.py
sleep 3
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4594 "screendump osc_gui.ppm" >/dev/null 2>&1
sleep 1
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4594 "screendump osc_gui2.ppm" >/dev/null 2>&1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
ls -la osc_gui.ppm osc_gui2.ppm 2>/dev/null
