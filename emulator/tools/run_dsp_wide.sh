#!/bin/sh
# Wide-net DSP-path breakpoint watch, frozen at reset (-S) for full coverage.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
rm -f dsp_wide.log
X32_DSP_LOGTRAFFIC=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dsp_wide_serial.log \
    -gdb tcp::1234 -S \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot > dsp_wide.log 2>&1 &
echo "qemu pid $!"
sleep 2
python3 /mnt/d/x32/emulator/tools/rsp_bpn.py 280 8013541c 8013551c 8012b58c 80135720 801356ac 80036f2c 80037660 80015e84 80015ec0 > dsp_wide_bp.log 2>&1 &
BPID=$!
sleep 55
python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/osc_control_test.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/osc_sub_test.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/osc_control_test.py 127.0.0.1 10023
wait $BPID
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "=== bp hits ==="
cat dsp_wide_bp.log
echo "=== dsp words ==="
python3 /mnt/d/x32/emulator/tools/analyze_dsp_traffic.py dsp_wide.log
tail -2 dsp_wide_serial.log
