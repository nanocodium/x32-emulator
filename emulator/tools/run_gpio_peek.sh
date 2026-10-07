#!/bin/sh
# Boot 8 s, peek GPIO1 registers used by the FPGA DONE check.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4565,server,nowait \
    -serial file:gpio_peek.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 9
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4565 \
    "xp/8wx 0x53fcc000" \
    "info registers"
sleep 3
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4565 \
    "xp/8wx 0x53fcc000" \
    "info registers"
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat gpio_peek.log
