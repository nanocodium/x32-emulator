#!/bin/sh
# Boot with synthesized corefs; inspect CPU state and FS objects at 12 s.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4561,server,nowait \
    -serial file:corefs_boot2.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 12
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4561 \
    "info registers" \
    "xp/4wx 0x801a7b70" \
    "xp/3wx 0x801a7e70"
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat corefs_boot2.log
echo "--- p3 header ---"
xxd -l 32 -s 0x4F00000 /mnt/d/x32/emulator/run/sd_core.img
