#!/bin/sh
# Boot with CSPI + FPGA debug logging.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
X32_CSPI_DEBUG=1 X32_FPGA_DEBUG=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:fpga_dbg_serial.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot > fpga_dbg_qemu.log 2>&1 &
sleep 15
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat fpga_dbg_serial.log
echo "--- fpga transfers (last 40) ---"
grep -a "FPGA in" fpga_dbg_qemu.log | tail -40
echo "--- cspi lines (last 60) ---"
grep -a -i "cspi" fpga_dbg_qemu.log | tail -60
