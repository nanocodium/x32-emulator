#!/bin/sh
# Plain boot, sample PC every 4 s, then read panic log buffer from RAM.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4563,server,nowait \
    -serial file:plain_sample.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
for i in 1 2 3 4 5 6 7; do
    sleep 4
    python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4563 "info registers" 2>/dev/null | grep -E "R15|R14|PSR"
done
echo "--- reason buffer ---"
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4563 "xp/48wx 0x802046a0" | tail -12
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat plain_sample.log
