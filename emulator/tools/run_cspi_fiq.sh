#!/bin/sh
# Boot with the interrupt-capable CSPI model; capture DSP-bus traffic,
# check that the firmware's FIQ streaming engine runs, and that OSC works.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
rm -f cspi_fiq.log
X32_DSP_LOGTRAFFIC=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:cspi_fiq_serial.log \
    -monitor tcp:127.0.0.1:4591,server,nowait \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot > cspi_fiq.log 2>&1 &
echo "qemu pid $!"
sleep ${BOOT_WAIT:-60}
python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/osc_control_test.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4591 "screendump cspi_fiq.ppm" >/dev/null 2>&1
sleep 5
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "=== serial tail ==="
tail -4 cspi_fiq_serial.log
echo "=== DSP bus ==="
grep -c 'DSP word' cspi_fiq.log
python3 /mnt/d/x32/emulator/tools/analyze_dsp_traffic.py cspi_fiq.log | head -6
