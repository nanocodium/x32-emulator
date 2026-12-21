# x32emu

Emulator project for the Behringer X32 / Midas M32 digital mixing console.
The real firmware (`dcpapp.bin`, SHARC DSP images, surface MCUs, FPGA bitstreams)
is the software; this project provides the hardware and a native physical console.

The emulator boots the real 4.13 firmware end to end: GUI rendering (VNC),
OSC control (UDP 10023), SD-backed persistence. No Python is used at runtime;
the tool is C++20 + CMake, the machine is a patched QEMU.

## Getting Firmware (User-Supplied)

No Behringer firmware, extracted binaries, or SD card images are included in this
repository or its releases. See the root [README](../README.md) for the full
quick-start guide.

1. Download the official X32 firmware (**4.13** recommended) from the
   [Behringer X32 product page](https://www.behringer.com/behringer/product?modelCode=0603-ACE)
   (**Downloads → Firmware**) and unzip `X32_Firmware_4.13.update`.
2. Either open **`x32launcher`** (home page GUI for Linux, macOS, and Windows)
   and click **Prepare SD + ELF**, or run the CLI commands below:

```sh
x32emu verify  X32_Firmware_4.13.update                          # verify header + member MD5s
x32emu mk-sd   X32_Firmware_4.13.update run/sd_core.img          # build 128 MB bootable SD image
x32emu mk-elf  X32_Firmware_4.13.update run4/dcpapp.elf          # build ARM926 ELF + boot config
```

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target x32emu x32panel x32launcher
```

## Usage

### Home page launcher (`x32launcher`)

`x32launcher` is a cross-platform app (Linux, macOS, Windows) that lets you:

- Browse for or auto-detect `x32emu`, `x32panel`, and patched `qemu-system-arm`
- Select `X32_Firmware_4.13.update`, verify it, and generate `sd_core.img` and `dcpapp.elf`
- Scan host audio devices and route host input L/R or a WAV file to any X32 channel pair
- Configure the tone generator, output tap (`main`/`monitor`), WAV recording, X-USB, PCM bridge, and AES50 endpoints
- Launch and stop the full emulator stack with live status and logs

### Native macOS & Windows panels

On macOS, CMake builds the native Cocoa/QuartzCore virtual X32 console (`x32panel` from `src/panel/macos_panel.mm`, `surface_proto.cpp`, `vnc_client.cpp`), launched automatically by `tools/run_x32_console.sh --panel` (default on macOS). It displays QEMU's live 800×480 TFT VNC screen alongside 25 motorized faders, colored scribble strips (`'D'`), `SEL`/`SOLO`/`MUTE` LEDs (`'L'`), channel & Main L/R/Solo meters (`'M'`), bank layer switches, and screen encoders over `X32_SURFACE_SOCK`. Headless validation runs via `x32panel --self-test`.

On Windows with Visual Studio or another CMake-supported Win32 toolchain, the
build also produces `x32panel.exe`. It is a native Win32/GDI full-size-console
surface (`src/panel/win32_panel.cpp`).

The WSL build continues to produce only the headless `x32emu` target because
the panel target is guarded by `WIN32`/`APPLE`.

```sh
x32emu inspect X32_Firmware_4.13.update        # verify container, list components
x32emu verify  X32_Firmware_4.13.update        # verify header + all member MD5s
x32emu extract X32_Firmware_4.13.update out/   # decrypt all members
x32emu tamper  X32_Firmware_4.13.update prefs/sysprefs "bright 80" "bright 81" out.update
x32emu mk-sd   X32_Firmware_4.13.update sd.img # build a bootable 128 MB SD card
x32emu mk-elf  X32_Firmware_4.13.update dcpapp.elf # build ARM926 ELF + boot config
x32emu run     X32_Firmware_4.13.update        # boot dcpapp.bin on the patched QEMU
```

`mk-sd` builds the complete card natively: MBR, and a corefs partition
containing all 197 package members in the on-disk corefs format with the DCP
rolling-cipher file encryption (byte-identical to the earlier research
tooling). The firmware creates the userfs on its second partition at first
boot.

Booting needs the patched QEMU (devices `fsl_esdhc`, `fsl_cspi`, `x32-fpga`,
`x32-dsp` with `X32_DSP_SOCK` co-simulation bridge, `x32-panel`, LAN9118
vendor PHY registers, UART2/UART3 surface and expansion board responders with
`X32_SURFACE_SOCK`, VNC):

```sh
sh qemu/build_qemu.sh                                   # build patched QEMU (WSL or macOS)
x32emu mk-sd X32_Firmware_4.13.update run/sd.img
x32emu run X32_Firmware_4.13.update \
    --workdir run --sd run/sd.img
```

For the turnkey live console (native macOS `x32panel` + VNC GUI + OSC + live Dual-SHARC DSPs + dynamic FPGA routing + UART2 surface socket) run:

```sh
sh tools/run_x32_console.sh --list-audio
sh tools/run_x32_console.sh --panel --audio-out coreaudio --audio-in coreaudio --audio-in-ch 1
```

Or run QEMU + `x32emu dsp-server` + `dsp-bench` explicitly (`--gui` starts VNC on localhost:5900, HMP monitor on 127.0.0.1:4590, and OSC forwarded on UDP 10023; `--audio-in` / `--audio-in-dev` / `--audio-out` / `--audio-out-dev` / `--audio-in-ch` select macOS CoreAudio devices):

```sh
x32emu dsp-bench run4/rec_fader.txt --seconds 2.0
x32emu dsp-server --sock /tmp/x32_dsp.sock --tone-ch 1 --tone-freq 1000 --tone-amp 0.25 --audio-out coreaudio
x32emu mk-sd X32_Firmware_4.13.update run/sd.img
X32_DSP_SOCK=/tmp/x32_dsp.sock X32_SURFACE_SOCK=/tmp/x32_surf.sock x32emu run X32_Firmware_4.13.update --sd run/sd.img --gui --timeout 0
```

It requires the patched QEMU (`qemu/build_qemu.sh`); the tool prefers
`$HOME/qemu/build/qemu-system-arm` (macOS) or `/root/qemu/build/qemu-system-arm`
(WSL/Linux) and honours `X32_QEMU`.
`tools/run_gui.sh` is a headless-DSP thin script equivalent.

### SHARC DSP interpreter, live co-simulation & regressions

`x32emu` includes a high-speed cycle-driven ADSP-21371 SHARC interpreter (`src/dsp/sharc_core.cpp`)
plus a lockstep Dual-SHARC Mix+FX co-simulation server (`src/dsp/dsp_server.cpp`, `x32emu dsp-server`)
that boots real `binary/mixdsp_image_48k_2` and `binary/fxdsp_image_48k_2` images
from their SPI-slave boot kernels, runs chained ping-pong SPORT DMA & inter-DSP float SPORT fabric,
processes live ARM FIQ parameter/readback frames, and feeds live meters and CoreAudio/WAV output:

```sh
sh tools/dsp_sport_regress.sh           # chained SPORT DMA interrupt servicing (Mix & FX)
sh tools/dsp_spiboot_regress.sh         # real SHARC SPI-slave boot kernel + 0x73E handshake
sh tools/dsp_fader_regress.sh           # end-to-end OSC fader -> ARM -> Mix SHARC -> SPORT TX (-20.04 dB)
./build/x32emu dsp-bench run4/rec_fader.txt --seconds 2.0  # 2-thread Mix+FX real-time benchmark
python3 tools/fpga_bitstream_regress.py # Lattice ECP5 LFE5U-25 bitstream & 7562 frame CRC16s
python3 tools/fpga_stream_regress.py    # live CSPI2 ECP5 bitstream & configured table writes
python3 tools/fpga_route_live_regress.py # live OSC -> CSPI2 FPGA routing -> SPORT audio matrix
python3 tools/board_enum_regress.py     # UART3 & UART2 Board #0..#13 enumeration (zero n/a)
python3 tools/cosim_live_regress.py     # Live QEMU <-> Dual-SHARC co-sim, meters, WAV & fader delta
python3 tools/surface_io_regress.py     # Bidirectional UART2 TX capture + fader/mute injection
python3 tools/panel_live_regress.py     # Live QEMU + Dual-SHARC + native macOS x32panel --self-test
```

`x32emu run` builds the bootloader hand-off config blob (`:CFG...`) and loads it
at 0x78000000 before starting `dcpapp.bin` at 0x80000000. Bring-up debug switches
and findings are in `BRINGUP_NOTES.md`.

Firmware files are user-supplied; none are redistributed.

## Layout

```
src/dcp/    DCP container: MD5, rolling XTEA, parse/verify/decrypt/encrypt/reseal
src/dsp/    ADSP-21371 SHARC interpreter + LLVM/Clang JIT v2 + live Dual-SHARC co-sim server
src/emu/    ELF32 wrapper + QEMU launcher
src/launcher/ cross-platform home page launcher app (x32launcher)
src/ldr/    SHARC LDR / SPI image loader
src/model/  full-size X32 model profile (member roles, surface hw revision)
src/panel/  native macOS Cocoa/VNC + UART2 surface UI (x32panel) & Win32 panel
tools/      launchers (`run_x32_console.sh`), regression suite, OSC/FPGA tools
```

See also: `EMULATION_STATUS.md` (hardware audit) and `BRINGUP_NOTES.md` (stage-1 findings).
