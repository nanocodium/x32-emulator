#!/bin/sh
cd /mnt/d/x32/emulator/run4 || exit 1
echo "=== sd_core_p2 with SPI trace (30s) ==="
X32_CSPI_DEBUG=1 timeout 30 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor none -serial file:core_p2_trace.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core_p2.img \
    -no-reboot 2> cspi_core_p2.log >/dev/null
echo "--- serial ---"
cat core_p2_trace.log
echo "--- CSPI tx count and sample ---"
grep -c 'CSPI@' cspi_core_p2.log
head -25 cspi_core_p2.log
