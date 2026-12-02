# Session State — X32 Full Hardware Emulator

Repo: https://github.com/nanocodium/x32-emulator (private)
Checkpoint date (UTC): 2026-11-20
Layout on disk: `/Users/nano/Documents/x32` (macOS APFS; originally `D:\x32` / `/mnt/d/x32` on Windows/WSL)

## What this is

Full-system, hardware-accurate Behringer X32 emulator: real `dcpapp.bin`
(ARM, i.MX25 in QEMU), real Mix/FX SHARC DSP images (native `x32emu`
interpreter), FPGA/SD/GPIO/LCDC/PHY/UART2-surface/UART3-expansion models.
No fake audio, no mock UI, no guest firmware patches.
Docs of record: `emulator/BRINGUP_NOTES.md`, `emulator/EMULATION_STATUS.md`.

## UPDATE 2026-11-20 (latest; supersedes 2026-10-10 and 2026-10-12 below)

1. **SHARC ADSP-21371 Mix & FX DSPs are FULL (end-to-end `-20.04 dB` fader-to-SPORT-TX audio proven):**
   - Root cause of the 2026-10-10/12 post-fader TX silence was a SHARC ISA decoding defect in `emulator/src/dsp/sharc_core.cpp`: in ADSP-2136x/2137x/214xx PRM Table 10-1 (p. 10-3), p. 10-12 (`Type 7a`), and p. 10-25 (`Type 19a`), the 3-bit destination index field in `MODIFY` / `BITREV` encodes **`Id ⊕ Is`** (`000` => `Id == Is`), and per PRM p. 9-69 `MODIFY` wraps circular buffers whenever `Ln != 0` independent of `MODE1.CBUFEN`.
   - Decoding bits `[29:27]` of `Type 19a` as raw `Id` caused `MODIFY(I7, 3)` at `0x90379` in the channel strip loop to overwrite `I0` (`0x99252`, biquad/dynamics state pointer) instead of advancing `I7` (`e0e32` pointer table), so the channel strip wrote its post-fader output back over raw input `0x99152` instead of `0x99A32`.
   - Also implemented in `sharc_core.cpp` / `sharc_core.h` / `main.cpp`:
     - `Type 19a` `Id = Is ^ ((ins >> 27) & 7)`, `force_cbuf = true`, and `rev=1` (`BITREV(Ia, data32)`).
     - `Type 7a` `Id = Is ^ ((ins >> 32) & 7)` and `force_cbuf = true`.
     - `Type 5a` (`bit43=0`) pre-compute source latching (`src_x`, `src_y`), full SIMD complementary register pair mapping (`R0-15 <-> S0-15`, `PX1 <-> PX2`, `USTAT1 <-> USTAT2`, `USTAT3 <-> USTAT4`, `ASTATx <-> ASTATy`, `STKYx <-> STKYy`), and independent per-PE condition evaluation.
     - `Type 5b` (`bit43=1`) `Dreg <-> CDreg` (`Rx <-> Sy`) swap.
     - `StatusCtx` `astaty` push/pop.
     - Mix DSP float-format inter-DSP RX channels (`SP2A`, `SP2B`, `SP3B`) in `cmd_dsp_replay` (`main.cpp`).
   - **Retractions**:
     - Retracted the 2026-10-10/12 "recorded console is unrouted" conclusion: both `run4/rec_fader.txt` (`--mark-ms 70000`) and `run4/rec_minimal.txt` (`--mark-ms 59000`) are completely routed.
     - Retracted the 2026-10-10 "TX converters BTF-skip because USTAT4.0 is 0" conclusion: `0x902fb`/`0x902fc` permanently set `ASTATx.BTF=0` and `ASTATy.BTF=1` so `0x90713: IF TF PM(I15,M9) = R0` acts as a PEy-only load (`S0 = PM(I15+1)`) paired with PEx's load (`R0 = PM(I14)`).
   - **Verified metrics (`sh tools/dsp_fader_regress.sh` PASS)**:
     - `rec_fader.txt` (`--mark-ms 70000`): `0xC088E` `0.998875 -> 0.0994389` (`-20.048 dB`), `0xE0ED3` `0.99887 -> 0.099439`, Main sum `0x99C6C` and Main L/R `0x99E29`/`0x99E2A` drop `0.222052 -> 0.022106` (**`-20.04 dB`**), SPORT TX `SP7B slot0/1` (`-13.06 -> -33.10 dBFS`, **`-20.04 dB`**), `SP5B slot6/7`, `SP7A slot6/7`, `SP7B slot2/3` (`-13.07 -> -33.11 dBFS`, **`-20.04 dB`**), passthrough `SP6A slot0` `-13.05 dBFS` (`0.00 dB`).
     - `rec_minimal.txt` (`--mark-ms 59000`): Bus 1/3 send `SP5A slot0/1` drops `-13.07 -> -33.11 dBFS` (**`-20.04 dB`**), Main L/R TX drops `-3.53 -> -23.56 dBFS` (**`-20.04 dB`**), `0.000000` 2nd/3rd harmonic distortion, clean linear 64-channel `--multitone` mixing.
     - FX DSP (`cs=1`) replay (`x32emu dsp-replay run4/rec_minimal.txt 1 --mark-ms 59000`): boots via SPI (`0.726 s`), applies 48 runtime frames, services 15,984 P6I with 0 unsupported, outputs active processed audio on `SP2A`, `SP3A`, `SP3B`, `SP5A`, `SP7A`.

2. **Surface & Expansion MCU Buses (`Board #0..#13`) Reverse-Engineered & Modelled in QEMU:**
   - **UART3 (`0x5000C000`, IRQ 18 — `libs/hw/hw_converters.cpp`, `hw_clocking.cpp`, `hw_p16.cpp`)**: `*<id>I#` ASCII protocol probed at `0x801363d4` for `Board #1..#6, #12`, plus `*8...#` -> `*8YY#` clock status poll (`0x8012e900`).
   - **UART2 (`0x43F94000`, IRQ 32 — `surface/surface.cpp`, `app/surface/x32/surface_x32.cpp`)**: `0xFE`-framed binary protocol (`0xFE, 0x80|id, cmd, subcmd, payload..., 0xFE, chk` with `0xFE 0xFF` byte-stuffing and 7-bit checksum) probed at `0x801055f8` (`cmd=0x42`) for `Board #7..#11` (`userctrl A1.9`, `chedit A1.8`, `fader_l A1.9`, `fader_m A1.9`, `fader_r A1.9`, matching `binary/<name>_A.bin` headers at offset `0x28..0x2B`).
   - Implemented in `emulator/qemu/patch_uart_boards.py` (wired into `emulator/qemu/build_qemu.sh`) and verified by `emulator/tools/board_enum_regress.py` (all 14 boards `Board #0..#13` enumerate with zero `n/a` slots).

3. **Native macOS QEMU + `x32emu` Build & Regression Suite:**
   - All QEMU patch scripts (`emulator/qemu/patch_*.py`, `fix_qemu2.py`, `build_qemu.sh`) and regression scripts (`emulator/tools/*_regress.*`) are now portable across Linux/WSL (`/root/qemu`) and macOS (`$HOME/qemu`).

4. **SHARC Performance Optimization (~22x Speedup) & 1:1 Accumulator/Bitfield Fidelity (`sharc_core.h/.cpp`):**
   - Added 4 independent 80-bit `MrAcc` accumulators (`mrf`/`mrb`/`msf`/`msb`), unified `RND` (`0x18..0x1F`), 80-bit `SAT`, `MODE1.TRUNC` bit 16 in `FIX`, register-form `FEXT`/`FDEP` (`exec_fext_fdep`), multi-wrap `post_mod()`, and `Type 15a` complementary `S`-register transfer.
   - Replaced per-instruction string trace/cache overhead with `exec_inst<bool Trace>`, O(1) `has_pending_interrupt()`, `collect_btf_stats`-gated `tst_sites`, lazy page-coherent RAM PM/DM aliasing (`pm_page_valid`/`dm_page_aliased`), zero-swap `compute_lane<PeY>` / `compute_imm_shift_lane<PeY>` templates, Block-0 `DecodedInst` cache (`0x80000..0x95556`), tight `run_cycles()` loop with idle & spin-wait fast-forward, and `-O3 -march=native` in `CMakeLists.txt`.
   - Speedups observed: 20M steps (`mixdsp --rx-tone`) `8.675s -> 0.44s real / 0.40s user` (`50.0 MIPS` raw active compute, **21.7x** speedup); `dsp_fader_regress.sh` (`585,251,580` steps) `>120s -> 8.43s real / 8.33s user` (`70.3` effective MIPS); `dsp_spiboot_regress.sh` `1.65s real / 1.46s user`; FX replay (`run4/rec_minimal.txt`) `3.10s real / 3.00s user` (`132.6` effective MIPS).

5. **Live QEMU <-> Dual-SHARC Co-Simulation + CoreAudio (`X32_DSP_SOCK` & `x32emu dsp-server`):**
   - Extended `emulator/qemu/x32_dsp.c` / `fsl_cspi.c` with `X32_DSP_SOCK` UNIX domain RPC, 256-word TX batching, per-CS FSM verify/READ sync, and `g_blocked_ns` virtual-clock compensation.
   - Added `emulator/src/dsp/dsp_server.{h,cpp}` (`x32emu dsp-server`): Mix (`cs=0`) + FX (`cs=1`) lockstep execution, inter-DSP IEEE-754 float SPORT fabric (`Mix SP4A/4B -> FX SP0A/0B` verified at FX `0x90198`; `FX SP2A/3A/3B -> Mix SP2A/2B/3B`), Q31 test tone injection, `--stats`, `--wav-out` (48 kHz stereo PCM), and `--audio-out coreaudio` (macOS `AudioToolbox` `AudioQueue`).
   - Verified by `tools/cosim_live_regress.py` (boot `39.2s` to `Board #13`, live `CS0`/`CS1` `0000073e`, `0` unsupported, live `/meters/1` `meter1[0]=0.3147 max=1.0000`, Main L `-3.51 -> -23.55 dBFS` = `-20.04 dB`, `wav_frames=93341`).

6. **Bidirectional UART2 Surface MCU Socket (`X32_SURFACE_SOCK`), Dynamic FPGA Routing, JIT v2 (1.51x RT), and Native macOS `x32panel`:**
   - **LLVM/Clang `.dylib` JIT v2 & Parallel 2-Thread Mix+FX (`sharc_jit.cpp`, `sharc_core.{h,cpp}`, `dsp_server.{h,cpp}`)**: parallel chunked compilation, deferred `MODE2.IMDW` commit, lazy `ensure_pm_valid`, exact ASTAT flag liveness, and 2-thread `ParallelCoSimRunner` achieve **`1.503x` RT** Mix, **`5.29x` RT** FX, and **`1.51x` RT** simultaneous 2-thread Mix+FX (`x32emu dsp-bench run4/rec_fader.txt --seconds 2.0`), with zero `diff` vs `X32_NO_JIT=1` (`dsp_fader_regress.sh`: `-20.04 dB`, `0` unsupported) plus CoreAudio `--list-audio`, `--audio-in`, `--audio-in-dev`, `--audio-out-dev`, and `--audio-in-ch` flags (live CoreAudio start on this host blocked by wedged system `coreaudiod`).
   - **Dynamic CSPI2 FPGA Routing -> SPORT Matrix (`x32_fpga.c`, `x32_dsp.c`, `dsp_server.cpp`)**: fixed CSPI2 bitstream/word alignment and forwarded 4-word `0x0007xxxx` routing writes (`cs=2`) to `FpgaMatrix`. Verified by `tools/fpga_stream_regress.py` (`table_writes=16`) and `tools/fpga_route_live_regress.py` (`W1=-3.51 dBFS`, `W2=-200.00 dBFS`, `W3=-3.51 dBFS` across OSC `/config/routing/IN/1-8` toggles).
   - **Native macOS Console Surface `x32panel` (`src/panel/*`, `tools/run_x32_console.sh`)**: full Cocoa UI + headless `--self-test` over VNC (`800x480`) + `X32_SURFACE_SOCK` (`'F'`/`'f'`, `'L'`/`'b'`, `'M'`, `'D'`/`'C'`, `'e'`). Verified by `tools/surface_io_regress.py` and `tools/panel_live_regress.py` (`vnc_size=800x480`, `Ch01/KICK` scribble, Mute LED `0->1`, OSC `/ch/01/mix/fader` `0.4995`, `/ch/01/mix/on` `0`).

---

## Historical updates (for reference; see retractions above)

###Verified state (2026-10-07)
1. **DSPs RUN (DMA-driven).** `tools/dsp_sport_regress.sh` passes: Mix 132/132 P6I, FX 85/85, 0 unsupported.
2. **Graphics fixed.** 800×480 indexed framebuffer + LCDC palette (`emulator/run4/graphics_fixed.png`).

### UPDATE 2026-10-08
- ARM→DSP path FIXED: QEMU CSPI had no IRQ + QEMU AVIC dropped level sources on vector reads. ARM FIQ streaming engine runs continuously.
- Real SHARC SPI-slave boot works for both images (`dsp_spiboot_regress.sh`).
- SIMD (PEx/PEy) implemented.

### UPDATE 2026-10-10 & 2026-10-12 (superseded by 2026-11-20 above)
- Traced CH1 signal path and recorded `run4/rec_routed.txt`, `run4/rec_sweep*.txt`, `run4/rec_minimal.txt`. (The post-fader TX silence diagnosed here was caused by the Type 19a/7a `Id ⊕ Is` ISA bug fixed on 2026-11-20.)

## Environment / commands (macOS & WSL)

- Rebuild QEMU: `sh /Users/nano/Documents/x32/emulator/qemu/build_qemu.sh`
- Rebuild x32emu: `cd /Users/nano/Documents/x32/emulator && cmake --build build -j`
- Offline DSP & FPGA regressions:
  - `cd /Users/nano/Documents/x32/emulator`
  - `sh tools/dsp_sport_regress.sh`
  - `sh tools/dsp_spiboot_regress.sh`
  - `sh tools/dsp_fader_regress.sh`
  - `./build/x32emu dsp-bench run4/rec_fader.txt --seconds 2.0`
  - `./build/x32emu dsp-server --list-audio`
  - `python3 tools/fpga_bitstream_regress.py`
- Live QEMU regressions:
  - `cd /Users/nano/Documents/x32/emulator`
  - `python3 tools/board_enum_regress.py`
  - `sh tools/eth_phy_regress.sh`
  - `python3 tools/lcdc_regress.py`
  - `python3 tools/fpga_stream_regress.py`
  - `python3 tools/fpga_route_live_regress.py`
  - `python3 tools/dsp_reply_regress.py`
  - `python3 tools/osc_meter_regress.py`
  - `python3 tools/sd_persist_regress.py`
  - `python3 tools/cosim_live_regress.py`
  - `python3 tools/surface_io_regress.py`
  - `python3 tools/panel_live_regress.py`
