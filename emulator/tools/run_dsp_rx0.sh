#!/bin/sh
# DSP bus with zero responses (X32_CSPI_RX0=1), 30 s.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
X32_CSPI_RX0=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4568,server,nowait \
    -serial file:dsp_rx0.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 12
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4568 "info registers" 2>/dev/null
sleep 12
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4568 "info registers" 2>/dev/null
sleep 6
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4568 "info registers" 2>/dev/null
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat dsp_rx0.log
