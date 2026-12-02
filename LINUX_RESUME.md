# Behringer X32 Full Hardware Emulator — Linux Continuation Handoff

**Checkpoint date (UTC):** 2026-11-20  
**Repository:** `https://github.com/nanocodium/x32-emulator` (private)  
**Source location on Mac:** `/Users/nano/Documents/x32`  
**Status docs of record:** `SESSION_STATE.md`, `emulator/EMULATION_STATUS.md`, `emulator/BRINGUP_NOTES.md`, `emulator/README.md`

---

## 1. Project Overview & Non-Negotiable Invariants

This project is a full-system, hardware-accurate Behringer X32 / Midas M32 emulator running stock firmware unmodified:

- **ARM SoC (i.MX25 / ARM926EJ-S) in patched QEMU v10.0.0 (`-M imx25-pdk`):**
  - Runs the real decrypted `dcpapp.bin` / `dcpapp.elf` from stock `X32_Firmware_4.13.update`.
  - Custom/patched hardware models in `emulator/qemu/`: `fsl_esdhc`, `fsl_cspi` (CSPI1–3), `x32_fpga` (Lattice ECP5 LFE5U-25 on CSPI2), `x32_dsp` (SHARC SPI slave + `X32_DSP_SOCK` RPC), `x32_panel` (i.MX25 LCDC 800x480 60 Hz over VNC `:5900`), `lan9118_phy` (vendor PHY regs + `imx_fec` / SLIRP UDP 10023), `imx_avic` (level-faithful IRQ reads), `patch_gpio.py` (FPGA DONE on GPIO1.2), and `imx_serial.c` (UART2 surface MCUs + `X32_SURFACE_SOCK`, UART3 expansion/converter/card/AES50 responders).
- **Dual ADSP-21371 SHARC DSPs (`x32emu` in `emulator/src/dsp/`):**
  - Runs real `binary/mixdsp_image_48k_2` (`cs=0`) and `binary/fxdsp_image_48k_2` (`cs=1`) booted from their SPI-slave boot kernels.
  - Native C++20 interpreter + Clang `.dylib`/`.so` JIT v2 (`sharc_jit.cpp`) + parallel 2-thread `ParallelCoSimRunner` (`dsp_server.cpp`), connected to QEMU over `X32_DSP_SOCK`.
- **Hard project rules:**
  - **Zero guest firmware patches** (`X32_Firmware_4.13.update`, `dcpapp.bin`, `mixdsp`, and `fxdsp` must run completely unmodified).
  - **No fake audio** and **no mock UI**.

### Files to Bring Over to Linux (if not tracked in Git)
In addition to cloning `x32-emulator` (or copying `/Users/nano/Documents/x32`), make sure you copy these local/untracked files into the matching paths on Linux:
- `X32_Firmware_4.13.update` (user-supplied stock firmware container)
- `emulator/run4/dcpapp.elf` (or regenerate via `x32emu` if needed), `emulator/run/sd_core.img` (or regenerate via `x32emu mk-sd`)
- DSP SPI recordings needed for offline replay & benchmarks:
  - `emulator/run4/rec_fader.txt`
  - `emulator/run4/rec_minimal.txt`

---

## 2. Verified Baseline (As of 2026-11-20)

All **17 sequential regressions** on the baseline stack pass with zero unsupported SHARC opcodes:

- **Boot & Peripherals:** Stock 4.13 boots to RTOS idle, mounts `corefs` and `userfs`, enumerates all 14 boards (`Board #0..#13`) with zero `n/a` entries (`board_enum_regress.py`), zero LAN9118 PHY warnings (`eth_phy_regress.sh`), 60 Hz 800x480 LCDC framebuffer over VNC (`lcdc_regress.py`), and SD card `/save` persistence across full reboot (`sd_persist_regress.py`).
- **Dual-SHARC DSP & JIT v2:**
  - SPI-slave boot (`dsp_spiboot_regress.sh`, `0x0000073E`), chained ping-pong SPORT DMA (`dsp_sport_regress.sh`: Mix 132/132 P6I, FX 85/85 P6I, `0` unsupported).
  - End-to-end `-20.04 dB` fader attenuation (`dsp_fader_regress.sh`, zero diff vs `X32_NO_JIT=1`).
  - `dsp-bench run4/rec_fader.txt --seconds 2.0`: **1.503x RT** Mix, **5.29x RT** FX, **1.51x RT** simultaneous 2-thread Mix+FX (`0` unsupported).
- **Dynamic FPGA Routing & Live Co-Sim:** `fpga_bitstream_regress.py` (7562 frames), `fpga_stream_regress.py`, `fpga_route_live_regress.py` (OSC `/config/routing/IN/1-8` -> CSPI2 `0x0007xxxx` -> `FpgaMatrix`), `cosim_live_regress.py`, `dsp_reply_regress.py`, `osc_meter_regress.py`.
- **Surface / Panel:** UART2 bidirectional surface protocol (`surface_io_regress.py`) + native macOS `x32panel` (`panel_live_regress.py`, 800x480 VNC + `Ch01/KICK` scribble + Mute LED + OSC updates).

---

## 3. Linux Setup, Build & Portability Notes

### 3.1 System Packages

**Debian / Ubuntu:**
```sh
sudo apt update
sudo apt install -y git cmake ninja-build clang g++ python3 python3-venv \
  pkg-config libglib2.0-dev libpixman-1-dev libslirp-dev zlib1g-dev \
  libfdt-dev tigervnc-viewer
# Optional for Linux live audio backend work (PipeWire / PulseAudio / ALSA):
sudo apt install -y libasound2-dev libpulse-dev libpipewire-0.3-dev
```

**Arch Linux (equivalent):**
```sh
sudo pacman -S --needed git cmake ninja clang gcc python pkgconf glib2 \
  pixman libslirp zlib dtc tigervnc alsa-lib libpulse pipewire
```

### 3.2 Build Patched QEMU v10.0.0 on Linux

**Important:** `emulator/qemu/build_qemu.sh` defaults `QEMU_DIR=/root/qemu` on non-macOS (`uname -s != Darwin`). Always pass `QEMU_DIR="$HOME/qemu"` when building as a regular user, and set `QEMU`/`X32_QEMU` to `$HOME/qemu/build/qemu-system-arm` when running scripts:

```sh
cd /path/to/x32
QEMU_DIR="$HOME/qemu" sh emulator/qemu/build_qemu.sh
export X32_QEMU="$HOME/qemu/build/qemu-system-arm"
export QEMU="$HOME/qemu/build/qemu-system-arm"
```

### 3.3 Build `x32emu` on Linux

```sh
cd /path/to/x32/emulator
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

Build artifacts: `emulator/build/x32emu` (`x32panel` is currently built only on `APPLE` or `WIN32`).

### 3.4 Known Linux Portability Caveats Observed in Source

1. **`emulator/CMakeLists.txt` (lines 12–70):**
   - Currently does not explicitly link `${CMAKE_DL_LIBS}` and `Threads::Threads` under `if(UNIX AND NOT APPLE)`. On modern glibc (>= 2.34) `dlopen`/`pthread` are in `libc`; on older distros, add `find_package(Threads REQUIRED)` and link `Threads::Threads ${CMAKE_DL_LIBS}`.
2. **`emulator/src/dsp/sharc_jit.cpp` (lines 1315, 1927–1979):**
   - Spawns `CXX` (defaults to `/usr/bin/clang++` if `CXX` is unset) with `-O2 -march=native -std=c++20 -fPIC -fno-exceptions -fno-rtti -w -I X32_SRC_DIR`, links with `-shared -fPIC` into `/tmp/x32_jit_cache/sharc_<key>.dylib`, and loads via `dlopen()`.
   - Make sure `/usr/bin/clang++` is installed (or export `CXX=g++`). Linux `dlopen` loads ELF shared objects even with a `.dylib` suffix, though changing the extension to `.so` under `#ifndef __APPLE__` is cleaner.
3. **`emulator/src/dsp/dsp_server.cpp` & `emulator/tools/run_x32_console.sh`:**
   - Live host audio I/O (`CoreAudioOut` / `CoreAudioIn`) is currently `#ifdef __APPLE__`. On Linux, `tools/run_x32_console.sh` defaults `AUDIO_OUT=none` and `AUDIO_IN=none`, while `--wav-out` works cross-platform.
   - To hear live audio and route a mic on Linux, implement a Linux audio backend (PipeWire / PulseAudio / ALSA or `miniaudio`) inside `dsp_server.cpp` alongside the jitter/watermark fixes in Section 4.
4. **Linux UI (`x32panel`):**
   - `CMakeLists.txt` only builds `x32panel` for `WIN32` (`src/panel/win32_panel.cpp`) and `APPLE` (`src/panel/macos_panel.mm`).
   - On Linux, you already have:
     - QEMU VNC display on `127.0.0.1:5900` (open with `vncviewer 127.0.0.1:5900`)
     - OSC on UDP `10023` (and native Linux `X32-Edit` once Bug 4 below is fixed!)
     - Reusable protocol/VNC classes in `emulator/src/panel/surface_proto.{h,cpp}` and `emulator/src/panel/vnc_client.{h,cpp}` if you later add an SDL2/GTK Linux `x32panel`.

---

## 4. Next Work: 4 Open Bugs Ready to Fix

Before moving to Linux, all 4 user-reported runtime issues were investigated on macOS. Three are 100% root-caused with exact implementation designs; the fourth (`X32-Edit`) only needs a quick handshake capture and UDP relay fix.

### Bug 1 — Master Outputs Not Audible (Pre-Fader vs Post-Fader Tap) — **100% Diagnosed**
- **File:** `emulator/src/dsp/dsp_server.cpp` (`mix_tx`, lines 664–690)
- **Root cause:** `mix_tx` currently taps `SP7B slot 0/1` (`n == 7 && ch == 1 && (slot == 0 || slot == 1)`). Live CSPI1 probe replay (`dsp-replay`) proved:
  - `SP7B slot 0/1` stays at `-1.10 dBFS` (`delta 0.00 dB`) when `/main/st/mix/fader` drops to `0.0` AND when `/config/solo/level` drops to `0.0` — it is **Pre-Fader Main L/R**.
  - **`SP5B slot 6/7`** (Out 15 / Out 16, default physical XLR Main L/R) and `SP7B slot 2/3` drop from `-1.10 dBFS` to `-102.67 dBFS` when `/main/st/mix/fader` is set to `0.0`, while remaining unaffected by `/config/solo/level`.
  - **`SP7A slot 6/7`** drops to `-102.67 dBFS` on Main LR fader `0.0` AND drops to `-86.51 dBFS` when `/config/solo/level` is set to `0.0` — this is **Monitor / Control Room L/R**.
- **Fix:**
  - Switch `mix_tx` default output tap to **`SP5B slot 6/7`** (`n == 5 && ch == 1 && (slot == 6 || slot == 7)`).
  - Add `--out-tap main|monitor` (default `main` -> `SP5B slot 6/7`; `monitor` -> `SP7A slot 6/7`) to `dsp_server.cpp` and `run_x32_console.sh`.
  - Add a `/main/st/mix/fader` `0.75 -> 0.0` attenuation check to `emulator/tools/cosim_live_regress.py` proving Master fader movement silences output.

### Bug 2 — Effects Don't Work (3 Compounding Causes) — **DMA & Return Wiring Diagnosed**
1. **Missing ADSP-21371 External Port Delay Line DMA (`sharc_core.{h,cpp}`, `sharc_jit.cpp`):**
   - Both `fxdsp_image_48k_2` (24 TCBs at `0xB8000..0xB80EF`) and `mixdsp_image_48k_2` (4 TCBs at `0xB8900..0xB8927`, channel/output delays) stream delay/reverb buffers through 16 MB external SDRAM (`0x04000000..0x043FFFFF`) on every audio block! `sdram` exists in `SharcCore`, but the DMA engines are unimplemented.
   - **Verified firmware register sequence (both DSPs):**
     - `LIRPTL` mask enables `0x2400`: `P6I` (bit 10 -> `0x90044`) and **`P9I` / `EP0I`** (bit 13 -> **`0x90050`**). Verify `sharc_core.cpp` maps `LIRPTL` bit 13 -> `0x90050`!
     - Each block, DSP writes:
       - `DM(0x180B) = 0x0217` (`DMAC0`: `DEN(0)=1 | TRAN(1)=1 WRITE Internal->SDRAM | CHEN(2)=1 | MASTER(4)=1 | DLM(9)=1`)
       - `DM(0x1826) = 0x038009` (FX) or `0x038909` (Mix) (`CPEP0`: triggers write chain)
       - 2 instructions AFTER `CPEP0`, writes `DM(0x180C) = 0x0215` (`DMAC1`: `DEN(0)=1 | TRAN(1)=0 READ SDRAM->Internal | CHEN(2)=1 | MASTER(4)=1 | DLM(9)=1`).
     - Therefore, **defer `DMAC0` completion and `P9I` latch by ~16–32 core cycles** after the `CPEP0` write so `DMAC1.DEN` is guaranteed enabled before the `P9I` ISR runs! (Note: at init, `DMAC1` is `0x20` with `DEN=0`, so only execute `CPEP1` when `DMAC1 & 1` is set.)
     - Both `0x90050` ISRs launch `CPEP1`: Mix writes `DM(0x1836) = 0x038913`; FX writes `DM(0x1836) = 0x03801d`.
   - **Verified 10-word Delay-Line TCB format:**
     - `tcb_base = (0x80000 | (cp & 0x7FFFF)) - 9`:
       - `[0] next_cp` (`0` stops chain, else next `cp`)
       - `[1] L` (external circular buffer length: `0x100000` FX, `0x200000` Mix)
       - `[2] B` (external base: `0x04000000..0x04300000`)
       - `[3] TP` (tap list base pointer in internal DM)
       - `[4] TC` (tap count, e.g., 12, 40, 16, 25)
       - `[5] EM` (signed external modifier, e.g., `+1` or `-1`)
       - `[6] EI` (external index in `[B, B+L)`)
       - `[7] IC` (internal count / samples per tap, e.g., 8 or 3)
       - `[8] IM` (signed internal modifier, e.g., `+2`)
       - `[9] II` (internal start address)
     - **Transfer loop:** For `t = 0..TC-1`, `tap_off = dm[TP + t]`; for `k = 0..IC-1`, `pos = wrap_mod((int64)(EI - B) + tap_off + k * EM, L)`, `ext_addr = B + pos`; if `TRAN==1` write `sdram[ext_addr - 0x04000000] = read_dm(in_idx)`, else `write_dm(in_idx, sdram[ext_addr - 0x04000000])`; `in_idx += IM`. Using `write_dm()` on reads preserves JIT/DM page coherence.
     - Check `sharc_jit.cpp` IOP memory accesses to ensure writes to `0x180B`/`0x180C`/`0x1826`/`0x1836` always route through `write_dm_slow` (not bypassed if `dm_page_aliased` ever matters — addresses `< 0x80000` already hit the slow path, verify!).
2. **Rotated FX -> Mix SPORT Return Wiring (`emulator/src/dsp/dsp_server.cpp`, lines 591–597, 702–710):**
   - Verified from `fxdsp` SPORT TCBs (`0xc0397..0xc03bf`) and `mixdsp` SPORT TCBs (`0xb8847..0xb8877`):
     - FX TX buffers: `FX SP3A` (`0xC0180`) = FX outputs `0..7`; `FX SP3B` (`0xC01C0`) = `8..15`; `FX SP2A` (`0xC0200`) = `16..23`.
     - Mix RX buffers: `Mix SP3B` (`0xB8140`) = FX returns `0..7`; `Mix SP2A` (`0xB8180`) = `8..15`; `Mix SP2B` (`0xB81C0`) = `16..23`.
   - `dsp_server.cpp` currently rotates all three wrongly (`FX SP2A -> Mix SP2A`, `FX SP3A -> Mix SP2B`, `FX SP3B -> Mix SP3B`).
   - **Fix mapping:**
     - `FX SP3A (n=3, ch=0)` -> `Mix SP3B (n=3, ch=1)` (`0..7`)
     - `FX SP3B (n=3, ch=1)` -> `Mix SP2A (n=2, ch=0)` (`8..15`)
     - `FX SP2A (n=2, ch=0)` -> `Mix SP2B (n=2, ch=1)` (`16..23`)
3. **Verify Mix -> FX Send Wiring (`Mix SP4A/4B` -> `FX SP0A/0B/1A`):**
   - Enabling CH1 -> Bus 13 (FX1 send) lit up `Mix SP4B slot 0/1` (`-6.20 dBFS`), while `fxdsp` configures **3** 8-slot RX SPORTs (`SP0A` `0xC0000`, `SP0B` `0xC0040`, `SP1A` `0xC0080`), and `dsp_server.cpp` `fx_rx` only feeds `n==0`.
   - **Action on Linux:** Inspect `fxdsp_image_48k_2` around `0x90188..0x90250` (and test live FX1 return) to confirm exact `Mix SP4A/4B` -> `FX SP0A/0B/1A` slot alignment, then add an automated FX wet-tail regression (`tools/fx_live_regress.py`: route CH1 -> Bus 13 FX1 with CH1->Main muted and assert non-zero FX1 wet return in Main L/R).

### Bug 3 — Crackly Audio & Linux Audio Backend (`emulator/src/dsp/dsp_server.cpp`)
- **Root causes in `dsp_server.cpp` (lines 112–165, 255–409, 745–747, 1284–1323):**
  1. `CoreAudioOut` starts before boot completes with `3 x 1024`-frame buffers and zero initial prefill; `rt_paced` paces off `steady_clock` with an empty `st.ring` while SPI bursts (`batch < 4096`) or clock drift cause `AudioRing::pop_frames()` to zero-pad mid-buffer.
  2. `CoreAudioIn` pushes `256`-frame (`5.33 ms`) chunks while `rt_paced` drains ~48 frames/ms via `pop_frames_hold()` with zero prefill, repeatedly hitting empty (`~187.5 Hz` zero gaps) plus 1024-frame hard jumps at line 151 (`if (w - rpos > 2048) rpos = w - 1024`).
- **Fix:**
  - Pace `dsp-server` directly from the output ring fill watermark (gate audio output draining on `booted[0] && booted[1]`, prefill ~2048 frames headroom, use smaller 512-frame output chunks).
  - Cap SPI socket batch drain per loop tick (e.g. 64–128 messages) between ring watermark checks so SPI bursts cannot starve audio callbacks.
  - Prefill `in_ring` (~768–1024 frames) before consuming and handle clock drift smoothly (1-sample slip/duplicate near high/low watermarks rather than 1024-sample jumps or zero-padding).
  - Record `out_underruns` and `in_underruns` in `stats.txt`.
  - Add a native Linux live audio backend (PipeWire / PulseAudio / ALSA) behind `#ifdef __linux__` using the same watermark pacing.

### Bug 4 — X32-Edit Won't Connect (`emulator/tools/run_x32_console.sh:134`)
- **Why:** QEMU forwards OSC via `-nic user,hostfwd=udp::10023-:10023`. Inside SLIRP, `dcpapp` gets IP `10.0.2.15`, so `/xinfo` replies with `"10.0.2.15"` as its console IP string and QEMU's SLIRP user-net does not answer LAN UDP broadcast `/xinfo` discovery.
- **Next step on Linux:**
  - Download Behringer's official Linux **X32-Edit** app to test locally on Linux!
  - Capture or inspect the exact UDP `/xinfo` / `/status` / `/info` exchange between X32-Edit and QEMU, then add a lightweight host-side UDP OSC bridge (listening on `:10023` + broadcast discovery and forwarding to QEMU on `:10123`) that rewrites the `/xinfo` IP string (`10.0.2.15` -> `127.0.0.1` or local LAN IP) and handles multi-packet replies cleanly.
  - Add an automated regression (`tools/x32edit_handshake_regress.py`).

---

## 5. Regression Suite Commands (Run from `emulator/`)

```sh
cd /path/to/x32/emulator

# Offline DSP & FPGA
sh tools/dsp_sport_regress.sh
sh tools/dsp_spiboot_regress.sh
sh tools/dsp_fader_regress.sh
./build/x32emu dsp-bench run4/rec_fader.txt --seconds 2.0
python3 tools/fpga_bitstream_regress.py

# Live QEMU regressions (set QEMU / X32_QEMU if not in /root/qemu)
export X32_QEMU="$HOME/qemu/build/qemu-system-arm"
python3 tools/board_enum_regress.py
sh tools/eth_phy_regress.sh
python3 tools/lcdc_regress.py
python3 tools/fpga_stream_regress.py
python3 tools/fpga_route_live_regress.py
python3 tools/dsp_reply_regress.py
python3 tools/osc_meter_regress.py
python3 tools/sd_persist_regress.py
python3 tools/cosim_live_regress.py
python3 tools/surface_io_regress.py
# panel_live_regress.py currently targets macOS x32panel
```
