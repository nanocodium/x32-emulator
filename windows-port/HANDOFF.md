# Handoff: run the RackWorks X32 + S16 on Windows, from the mod jar alone

Written 2026-12-13. You are continuing another AI's work. The user is a non-expert who wants short, plain answers.

## Goal (user's words)
> can u really quickly build the x32 emulator and ensure it should work on a windows machine all of this should just be in the mod and work on a windows machine

Done means: a Windows player puts one RackWorks jar in `mods`, places a powered X32 (and S16), and it boots with working
screen, controls and audio. No manual installs, and no paths from the developer's PC. Linux must keep working.

## Status (updated 2026-12-14)
The Windows port is **built and works under Wine; it has not been tried on a real Windows PC.** Everything below "What blocks Windows"
is kept as background; items 1-6 there are done.

| Piece | Where |
|---|---|
| `x32emu` changes (TCP bridge, 16 MB stack, `supervise`, bundled compiler lookup, accepted sockets made blocking) | `/mnt/data/x32/emulator` (uncommitted) |
| QEMU changes for Windows | `qemu-windows-changes.patch`, on top of `qemu-10.0.0-x32-s16.patch` (not in `~/qemu`) |
| Built Windows programs, DLLs and trimmed compiler | `programs/` |
| Mod side | `rackworks-x32-merged-src.tar.gz`: `x32/BundledEmulator.java`, both `*InstanceManager.java`, `tools/pack_windows_emulator.py` |

How it fits together: the jar holds `rackworks_emulator/windows-x64.zip` and `.list`. When a desk is first powered, `BundledEmulator` unpacks it
to `%LOCALAPPDATA%\RackWorks\emulator-<hash>` (or the game folder, or ProgramData, if that path has non-ASCII letters, which GCC cannot
open), then starts every program as `x32emu.exe supervise --parent <game pid> -- program args`, so nothing outlives the game.
Test the Windows path on Linux with `-Drackworks.emulator.runner=wine -Drackworks.emulator.folder=<dir>`.

Finished jar: `rackworks-4.5.0-allprs24-x32-s16-windows.jar` (based on allprs24; the pack's `allprs25` has one unplug fix and no X32/S16, not merged).
Tests: 835/835 in-game tests with the Windows programs under Wine and again with the Linux ones.

Still open: a real Windows PC (audio timing, antivirus, SmartScreen), and the virtual USB card, which stays Linux-only.

## How it works
RackWorks is a Minecraft Forge 1.20.1 mod (Java 17). Each console starts two native programs and talks to them over localhost:
- **X32** = `x32emu dsp-server` (audio DSP) + patched QEMU 10.0.0 `-M imx25-pdk` running real firmware `dcpapp.elf` + SD image.
- **S16** = `x32emu s16-server` + the same QEMU binary, `-machine s16`, running `s16_flash_boot.bin`.

Launch code: `x32/X32InstanceManager.java` and `s16/S16InstanceManager.java` (package `com.rackworks`), methods `launch` and `discoverToolchain`.
They look only at Linux/developer paths today; nothing native is in the jar.

## Where things are
All on the user's Linux PC. Files in this folder are copies made for you.
- `rackworks-x32-merged-src.tar.gz` - **the mod source to build from** (commit `fe8aee29`, branch `x32merge`), standalone, no git history.
  `/mnt/data/x32/rackworks-x32-merged.bundle` has the history but needs GitHub main fetched first.
- `/mnt/data/x32/Rackworks` - user's checkout. **Do not build pack jars from it**: it lacks blocks the pack uses. It has uncommitted S16 fixes.
- `/mnt/data/x32/emulator` - `x32emu` source (CMake), with uncommitted S16 fixes. `/mnt/data/x32` is a git repo whose LFS filter fails (`git-lfs` missing).
- `~/qemu` - patched QEMU source; Linux build in `~/qemu/build`. `qemu-10.0.0-x32-s16.patch` is its full change set against tag v10.0.0.
  Prefer this patch to `emulator/qemu/*.py`: those scripts only cover the X32, not the S16 machine.
- Firmware/data to bundle:
  - `/mnt/data/x32/emulator/run4/dcpapp.elf` (1.5 MB)
  - `/mnt/data/x32/emulator/run/sd_core.img` (128 MB, about 8 MB gzipped)
  - `/mnt/data/x32/tmp/s16fw_analysis/s16_flash_boot.bin` (128 KB)
- `/mnt/data/x32/dist/x32-emulator-windows-x86_64` - old (2 Dec) package. Has an outdated `x32emu.exe` and **no QEMU exe**.
- Pack: `/home/nano/.local/share/ModrinthApp/profiles/Unknowable_s Theatrical Pack/` - `mods/rackworks-4.5.0-allprs24-x32-s16.jar` (262 MB).

## What blocks Windows
1. **No Windows QEMU.** Cross-compile on Linux with the installed `x86_64-w64-mingw32-gcc` 16.2.0 (UCRT, matches the packages).
   Extract the packages into one prefix and point pkg-config there; their `.pc` files say `prefix=/ucrt64`, so override it.
   Needed: `--target-list=arm-softmmu`, VNC (needs pixman), slirp. Ship the exe plus the DLLs it imports.
2. **S16 QEMU code is POSIX-only.** `hw/misc/s16_board.c` uses `sys/socket.h`, `sys/un.h`, `AF_UNIX`, `close()`, `errno`.
   `hw/arm/s16.c` writes flash with `open(path, O_WRONLY)`; Windows needs `O_BINARY` or the image gets corrupted.
   `hw/ssi/x32_dsp.c` and `hw/char/imx_serial.c` already have Windows branches; copy their style.
3. **S16 bridge server is stubbed on Windows.** `emulator/src/stagebox/s16_server.cpp`, `S16FpgaBridgeServer`: `start()` returns
   "not supported on Windows yet" and `accept_loop()` is empty. Suggested: accept `tcp:127.0.0.1:PORT` on both sides
   (`--fpga-bridge` and env `S16_FPGA_BRIDGE`) with TCP_NODELAY, and have Java pass that on Windows.
4. **The DSP needs a C++ compiler while running.** `emulator/src/dsp/sharc_jit.cpp` generates C++ and runs `clang++`/`g++`, with
   `-march=native`, then loads the DLL. Without a compiler it falls back to an interpreter, expected to be far too slow
   (the compiled version already only just reaches real time on a busy PC). Precompiling looks insufficient: the DSP code changes in use
   (69 cached variants on this PC, some from tests). Plan: ship a trimmed g++ from the packages (`g++`, `cc1plus`, `as`, `ld`, `collect2`, their DLLs,
   C++ and Windows headers, static libs; drop `cc1`, `lto1`, docs) and set `CXX` and `X32_JIT_CACHE` (a lasting folder) from Java.
   Check paths containing spaces and non-ASCII user names: the code uses the `A` Windows APIs.
5. **USB/IP is Linux-only.** On Windows leave out the four `third_party/usbip-server` files and stub
   `start_xusb_usbip_device`/`stop_xusb_usbip_device` (`src/dsp/xusb_usbip.cpp`); do not pass `--xusb`. Lost on Windows: the virtual USB sound card only.
6. **Java side.** Bundle the natives as resources, unpack once to a versioned folder outside the world (check hashes, write then rename,
   safe if two games start together), and use that in both `discoverToolchain` methods. Keep explicit env/property overrides first.
   - `namedQemu` tries a symlink; on Windows it normally falls back to the real file. QEMU needs its DLLs beside it.
   - `Files.isExecutable` and `/proc`, `/sys`, `/home` lookups must be harmless on Windows. Networking there is QEMU user mode.
   - Windows does not kill child processes with the game; consider a job object or a parent-PID check so a crash leaves nothing running.
   - Windows timers are coarse (about 15 ms). Look at `sleep_for`/`sleep_until` in `src/stagebox`; `timeBeginPeriod(1)` may be needed (`winmm` is already linked).

## Suggested order
1. `x32emu.exe` (items 3, 5). 2. QEMU exe (1, 2). 3. Trimmed compiler (4). 4. Java bundling (6). 5. Test. 6. Jar.

`x32emu` configure that was used, from `/mnt/data/x32/emulator`:
```bash
cmake -S . -B /some/temp/winbuild -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ -DCMAKE_EXE_LINKER_FLAGS="-static"
```
Mod build: `./gradlew build --offline` in the extracted source.

## Testing
- Wine (wine-staging 11.23) is installed. It can check boot, screen, sockets, the bundled compiler and unpacking.
  It is **not proof for real Windows**, especially audio timing and antivirus. Say so to the user, and have a real Windows PC try it.
- Check: X32 boots and shows its screen; a fader moves; audio passes; an effect change still runs compiled code; S16 links and passes audio.
- Last Linux results: 835/835 in-game tests pass. Unit tests: 838 run, one failure that was there before
  (`ModelDetailFitTest.eachLevelFitsTheCardsItShould`, texture budget).
- In-game tests need `X32_BRIDGE=off` here: the user's Mullvad VPN blocks local network traffic.

## State of the user's PC, and limits they or the setup impose
- The game was running when this was written. Game tests use the same ports and made the user's X32 restart once, so check it is closed first.
  Replacing the jar only takes effect at the next launch.
- Other emulators run here (`/mnt/data/Wing-emu`, a `qemu-system-x86_64` VM) and are not part of this. Stop only processes you started.
- The previous AI did not commit, push, or change the VPN; the user has not asked for any of these.
- Keep exactly one RackWorks jar in `mods` and move old ones to `mods-backup`. Pack updates have put a plain `rackworks-4.5.0-allprsNN.jar`
  back beside it, which makes the X32 vanish. Before installing, compare jar contents with the old one so no blocks are lost.
- No symlinks inside world folders: Minecraft then refuses to open the world.
- Disk: about 7.8 GB free on `/`, 64 GB on `/mnt/data`.
- The firmware is Behringer's and GCC/QEMU are GPL. The user asked for everything in the mod for their pack; raise this before any public upload.

## Known issue, not Windows-specific
Some crackle remains when the PC is busy: the X32 DSP emulation runs at about 80-99% of real time under load.
