#!/bin/sh
# Verify the panel mirror refreshes: two screendumps 5 s apart must differ.
cd /mnt/d/x32/emulator/run4 || exit 1
rm -f panel_a.ppm panel_b.ppm
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4577,server,nowait \
    -serial file:panel_live.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 35
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4577 "screendump panel_a.ppm" >/dev/null 2>&1
sleep 5
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4577 "screendump panel_b.ppm" >/dev/null 2>&1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
ls -la panel_a.ppm panel_b.ppm 2>/dev/null
if cmp -s panel_a.ppm panel_b.ppm; then
    echo "IDENTICAL (panel not updating)"
else
    echo "DIFFERENT (panel is live)"
fi
