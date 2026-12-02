#!/bin/sh
# Interactive emulator: VNC display + OSC + TCP bridge for Windows UI.
# VNC -> localhost:5900, OSC (in WSL) -> udp 10023, bridge TCP -> 10024.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
pkill -9 -f osc_bridge.py 2>/dev/null
sleep 1
rm -f gui_run.log
setsid /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -vnc 0.0.0.0:0 \
    -monitor tcp:127.0.0.1:4590,server,nowait \
    -serial file:gui_run.log \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_native.img \
    -no-reboot >/dev/null 2>&1 < /dev/null &
echo "qemu pid $!"
setsid python3 /mnt/d/x32/emulator/tools/osc_bridge.py 10024 127.0.0.1 10023 \
    >bridge.log 2>&1 < /dev/null &
echo "bridge pid $!"
sleep 2
ss -tln | grep -E ':(5900|10024|4590)' || true
