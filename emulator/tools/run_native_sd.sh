#!/bin/sh
# Boot with the C++-generated SD image; verify GUI + OSC.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4601,server,nowait \
    -serial file:native_sd.log \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_native.img \
    -no-reboot >/dev/null 2>&1 &
sleep 35
python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023 | head -4
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4601 "screendump native_sd.ppm" >/dev/null 2>&1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
ls -la native_sd.ppm 2>/dev/null
echo "--- serial ---"
tail -8 native_sd.log
