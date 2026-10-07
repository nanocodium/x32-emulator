#!/bin/sh
# Persistence test: long run A sets a name + saves; boot B reads it back.
cd /mnt/d/x32/emulator/run4 || exit 1
run_qemu() {
    /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
        -display none -monitor tcp:127.0.0.1:4599,server,nowait \
        -serial file:$1 \
        -nic user,hostfwd=udp::10023-:10023 \
        -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
        -no-reboot >/dev/null 2>&1 &
}

pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "=== boot A: set state, wait 90 s ==="
run_qemu persist_a.log
sleep 35
python3 - <<'PYA'
import socket, struct, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("0.0.0.0",0)); s.settimeout(1)
def pad4(b): return b + b"\x00"*((4-len(b)%4)%4)
def ask(addr,*args):
    tags=","; body=b""
    for a in args:
        if isinstance(a,str): tags+="s"; body+=pad4(a.encode()+b"\x00")
        elif isinstance(a,float): tags+="f"; body+=struct.pack(">f",a)
    s.sendto(pad4(addr.encode()+b"\x00")+pad4(tags.encode()+b"\x00")+body, ("127.0.0.1",10023))
    time.sleep(1)
    try: return s.recvfrom(4096)[0]
    except socket.timeout: return None
ask("/ch/03/config/name","PERSIST2")
print("set ch03 name:", ask("/ch/03/config/name"))
ask("/save","PERSIST2")
PYA
sleep 90
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 3

echo "=== boot B: read back ==="
run_qemu persist_b.log
sleep 35
python3 - <<'PYB'
import socket, struct, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("0.0.0.0",0)); s.settimeout(1)
def pad4(b): return b + b"\x00"*((4-len(b)%4)%4)
def ask(addr,*args):
    tags=","; body=b""
    for a in args:
        if isinstance(a,str): tags+="s"; body+=pad4(a.encode()+b"\x00")
        elif isinstance(a,float): tags+="f"; body+=struct.pack(">f",a)
    s.sendto(pad4(addr.encode()+b"\x00")+pad4(tags.encode()+b"\x00")+body, ("127.0.0.1",10023))
    time.sleep(1)
    try: return s.recvfrom(4096)[0]
    except socket.timeout: return None
print("ch03 name after reboot:", ask("/ch/03/config/name"))
PYB
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
