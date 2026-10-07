#!/bin/sh
# Boot with zero CSPI responses for childless controllers (DSP bus probe).
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
X32_CSPI_DEBUG=1 X32_CSPI_RX0=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dsp_dbg_serial.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot > dsp_dbg_qemu.log 2>&1 &
sleep 15
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat dsp_dbg_serial.log
echo "--- CSPI1 (DSP) traffic ---"
grep -a "CSPI@43fa4000" dsp_dbg_qemu.log | head -40
echo "--- counts ---"
grep -ac "CSPI@43fa4000" dsp_dbg_qemu.log
grep -a "CSPI@" dsp_dbg_qemu.log | awk '{print $1, $2}' | sort | uniq -c | head
