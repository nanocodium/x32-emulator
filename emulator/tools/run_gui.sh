#!/bin/sh
# X32 emulator with live VNC display and OSC control.
#
# Run from Windows:  wsl -u root -e sh /mnt/d/x32/emulator/tools/run_gui.sh
# Connect a VNC viewer to  localhost:5900.
# Control with OSC on UDP 10023 (X32-Edit or scripts), e.g.:
#   python3 tools/osc_probe.py          -> /xinfo replies
#   python3 tools/osc_control_test.py   -> sets /ch/01 name + fader
#
# Serial console log: run4/gui_run.log
# HMP monitor:        tcp:127.0.0.1:4590
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -vnc 0.0.0.0:0 \
    -monitor tcp:127.0.0.1:4590,server,nowait \
    -serial file:gui_run.log \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_native.img \
    -no-reboot >/dev/null 2>&1 &
echo "X32 emulator running (PID $!)"
echo "  VNC: localhost:5900"
echo "  OSC: udp/localhost:10023  (guest $10.0.2.15)"
