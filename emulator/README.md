# x32emu

Emulator project for the Behringer X32 / Midas M32 digital mixing console.
The real firmware (`dcpapp.bin`, SHARC DSP images, surface MCUs, FPGA bitstreams)
is the software; this project provides the hardware and a native physical console.

The emulator boots the real 4.13 firmware end to end: GUI rendering (VNC),
OSC control (UDP 10023), SD-backed persistence. No Python is used at runtime;
the tool is C++20 + CMake, the machine is a patched QEMU.

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## Usage

```sh
x32emu inspect X32_Firmware_4.13.update        # verify container, list components
x32emu verify  X32_Firmware_4.13.update        # verify header + all member MD5s
x32emu extract X32_Firmware_4.13.update out/   # decrypt all members
x32emu tamper  X32_Firmware_4.13.update prefs/sysprefs "bright 80" "bright 81" out.update
x32emu mk-sd   X32_Firmware_4.13.update sd.img # build a bootable 128 MB SD card
x32emu run     X32_Firmware_4.13.update        # boot dcpapp.bin on the patched QEMU
```

`mk-sd` builds the complete card natively: MBR, and a corefs partition
containing all 197 package members in the on-disk corefs format with the DCP
rolling-cipher file encryption (byte-identical to the earlier research
tooling). The firmware creates the userfs on its second partition at first
boot.

Booting needs the patched QEMU (devices `fsl_esdhc`, `fsl_cspi`, `x32-fpga`,
`x32-dsp`, `x32-panel`, VNC):

```sh
sh qemu/build_qemu.sh                                   # build patched QEMU in WSL
x32emu mk-sd X32_Firmware_4.13.update run/sd.img
x32emu run X32_Firmware_4.13.update \
    --qemu /root/qemu/build/qemu-system-arm \
    --workdir run --sd run/sd.img
```

For the full interactive console (GUI + OSC) the native tool is the single
entry point:

```sh
x32emu mk-sd X32_Firmware_4.13.update run/sd.img
x32emu run X32_Firmware_4.13.update --sd run/sd.img --gui --timeout 0
```

`--gui` starts the patched QEMU with VNC on localhost:5900 (view the live
console screen), the HMP monitor on 127.0.0.1:4590, and OSC forwarded on UDP
10023. It requires the patched QEMU (`qemu/build_qemu.sh`); the tool prefers
`/root/qemu/build/qemu-system-arm` and honours `X32_QEMU`.
`tools/run_gui.sh` is a thin script equivalent.

`x32emu run` builds the bootloader hand-off config blob (`:CFG...`) and loads it
at 0x78000000 before starting `dcpapp.bin` at 0x80000000. Bring-up debug switches
and findings are in `BRINGUP_NOTES.md`.

Firmware files are user-supplied; none are redistributed.

## Layout

```
src/dcp/    DCP container: MD5, rolling XTEA, parse/verify/decrypt/encrypt/reseal
src/emu/    ELF32 wrapper + QEMU launcher
src/model/  full-size X32 model profile (member roles, surface hw revision)
tools/      hmp.ps1 (QEMU monitor client for debugging)
```

See also: `EMULATION_STATUS.md` (hardware audit) and `BRINGUP_NOTES.md` (stage-1 findings).
