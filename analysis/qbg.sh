#!/bin/sh
# Start a background QEMU that outlives the launcher (setsid + log).
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
rm -f bg_serial.log
setsid /root/qemu/build/qemu-system-arm -M imx25-pdk \
    -kernel dcpapp.elf -display none -serial file:bg_serial.log \
    -monitor tcp:127.0.0.1:4592,server,nowait \
    -gdb tcp::1234 \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 < /dev/null &
echo "started $!"
