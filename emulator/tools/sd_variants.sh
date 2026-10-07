#!/bin/sh
# Run the firmware against each SD variant and print serial output.
cd /mnt/d/x32/emulator/run4 || exit 1
for v in part1 part3; do
    echo "=== $v ==="
    timeout 20 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
        -display none -monitor none -serial "file:sdv_$v.log" \
        -drive if=sd,index=0,format=raw,file="/mnt/d/x32/emulator/run/sd_$v.img" \
        -no-reboot >/dev/null 2>&1
    cat "sdv_$v.log"
done
