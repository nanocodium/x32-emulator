#!/bin/sh
# Boot, then breakpoint self-test on live guest.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dsp_bptest_serial.log \
    -gdb tcp::1234 \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 50
python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/rsp_bptest.py
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
tail -2 dsp_bptest_serial.log
