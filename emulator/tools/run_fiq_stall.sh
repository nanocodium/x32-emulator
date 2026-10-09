#!/bin/sh
# Boot, let the FIQ engine start and stall, then inspect it via late GDB.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
rm -f rec_stall.txt
X32_CSPI_REC=rec_stall.txt /root/qemu/build/qemu-system-arm -M imx25-pdk \
    -kernel dcpapp.elf -display none -serial file:stall_serial.log \
    -gdb tcp::1234 -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep ${WAIT:-40}
python3 /mnt/d/x32/emulator/tools/rsp_fiqstate.py 25
pkill -9 -x qemu-system-arm 2>/dev/null
