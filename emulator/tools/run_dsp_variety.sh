#!/bin/sh
# Boot, attach DSP-path breakpoints, drive wide parameter variety.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
rm -f dsp_var.log
X32_DSP_LOGTRAFFIC=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dsp_var_serial.log \
    -gdb tcp::1234 \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot > dsp_var.log 2>&1 &
echo "qemu pid $!"
sleep 50
python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/rsp_bpn.py 120 8012b58c 80135720 801356ac 80036f2c 80037660 > dsp_var_bp.log 2>&1 &
BPID=$!
sleep 8
python3 /mnt/d/x32/emulator/tools/osc_variety.py 127.0.0.1 10023
wait $BPID
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "=== bp hits ==="
cat dsp_var_bp.log
echo "=== dsp words ==="
python3 /mnt/d/x32/emulator/tools/analyze_dsp_traffic.py dsp_var.log
tail -2 dsp_var_serial.log
