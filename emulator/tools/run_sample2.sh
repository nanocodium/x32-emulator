#!/bin/sh
# Plain boot, sample full register file every 4 s, then read panic log buffer.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4567,server,nowait \
    -serial file:plain_sample2.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
for i in 1 2 3 4 5 6; do
    sleep 4
    python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4567 "info registers" 2>/dev/null
done
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat plain_sample2.log
