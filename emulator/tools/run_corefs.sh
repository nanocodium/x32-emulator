#!/bin/sh
# Boot with a synthesized corefs on SDC.1 (p2), dump FS state at 12 s.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4560,server,nowait \
    -serial file:corefs_boot.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 12
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4560 \
    "xp/32wx 0x801a7e04" \
    "xp/8wx 0x801a7b48"
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat corefs_boot.log
