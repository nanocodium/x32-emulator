#!/bin/sh
# 60 s stability check after full boot.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4570,server,nowait \
    -serial file:stability.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 30
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4570 "info registers" 2>/dev/null | tail -3
sleep 30
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4570 "info registers" 2>/dev/null | tail -3
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat stability.log
