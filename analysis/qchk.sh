#!/bin/sh
ps aux | grep qemu-system-arm | grep -v grep | wc -l
tail -c 400 /mnt/d/x32/emulator/run4/pcchk_serial.log
