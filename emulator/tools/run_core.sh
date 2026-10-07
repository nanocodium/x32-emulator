#!/bin/sh
cd /mnt/d/x32/emulator/run4 || exit 1
for v in p1 p2; do
    echo "=== sd_core_$v ==="
    timeout 25 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
        -display none -monitor none -serial "file:core_$v.log" \
        -drive if=sd,index=0,format=raw,file="/mnt/d/x32/emulator/run/sd_core_$v.img" \
        -no-reboot >/dev/null 2>&1
    cat "core_$v.log"
done
