#!/bin/sh
# Log FPGA bus traffic for 60 s after boot.
cd /mnt/d/x32/emulator/run4 || exit 1
rm -f fpga_rt.log
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
X32_FPGA_DEBUG=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:fpga_rt_serial.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot > fpga_rt.log 2>&1 &
sleep 60
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
wc -l fpga_rt.log
echo "--- last 30 transfers ---"
tail -30 fpga_rt.log
