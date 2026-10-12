#!/bin/sh
# Boot QEMU frozen (-S), attach GDB immediately, observe builder from reset.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
setsid /root/qemu/build/qemu-system-arm -M imx25-pdk \
    -kernel dcpapp.elf -display none -serial file:gdb_early_serial.log \
    -monitor tcp:127.0.0.1:4592,server,nowait \
    -gdb tcp::1234 -S \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 < /dev/null &
echo "started frozen $!"
sleep 2
python3 /mnt/d/x32/emulator/tools/gdb_builder.py ${1:-120}
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4592 "quit" >/dev/null 2>&1
sleep 2
pkill -9 -x qemu-system-arm 2>/dev/null
