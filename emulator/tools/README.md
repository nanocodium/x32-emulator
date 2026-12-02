# Emulator dev tools

All scripts run in WSL (root): wsl -u root -e sh <tool>.sh (use sed -i 's/\r$//' after copying
from Windows; the files here are kept LF).

## Current working pieces

- hmp_wsl.py + dump_ram.sh — QEMU HMP over TCP; RAM dump via pmemsave
  (size must be decimal, filename relative when running the Linux QEMU).
- 
sp_watch6.py + 
un_min.sh — gdbstub write-watchpoint client.
  Start QEMU with -S -s; the client queries stop state (?), inserts Z2,
  continues and reports hits with PC/registers. RSP checksums must be two ASCII
  hex digits; acknowledge each reply with +.
- parse_userfs.py, pack_corefs.py, mk_sd.py, mk_sd_variants.py —
  SD image / USERFS / DCP container experiments.
- sd_variants.sh, 
un_core.sh, 
un_core_trace.sh — boot runs against
  SD image variants.

## Boot runs


un_min.sh currently boots 
un4/dcpapp.elf on 
un/sd.img with the gdbstub.
Plain runs use /root/qemu/build/qemu-system-arm directly (see project README).
