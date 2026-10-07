#!/bin/sh
# Boot to GUI and capture the panel console via HMP screendump.
cd /mnt/d/x32/emulator/run4 || exit 1
rm -f panel.ppm
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4576,server,nowait \
    -serial file:panel_boot.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 45
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4576 "screendump panel.ppm" 2>/dev/null | tail -4
ls -la panel.ppm 2>/dev/null || echo "no ppm"
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial tail ---"
tail -4 panel_boot.log
