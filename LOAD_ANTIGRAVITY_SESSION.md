# Loading & Continuing This Antigravity Session on Linux

## 1. Mac Session Details

- **Conversation ID:** `e3b6f2dd-7256-4f72-830e-e5f83a2fbe68`
- **Mac Repo Path:** `/Users/nano/Documents/x32`
- **Mac Brain / Artifacts / Logs Directory:**
  `/Users/nano/.gemini/antigravity/brain/e3b6f2dd-7256-4f72-830e-e5f83a2fbe68`
- **Compact Transcript (1,893+ steps):**
  `/Users/nano/.gemini/antigravity/brain/e3b6f2dd-7256-4f72-830e-e5f83a2fbe68/.system_generated/logs/transcript.jsonl`
- **Full Transcript:**
  `/Users/nano/.gemini/antigravity/brain/e3b6f2dd-7256-4f72-830e-e5f83a2fbe68/.system_generated/logs/transcript_full.jsonl`

> **Why a clean handoff on Linux is recommended:**
> 1. Antigravity's local session database uses active SQLite WAL locks; copying raw SQLite state across OSes while Antigravity is running risks DB corruption.
> 2. This Mac conversation had its active workspace pinned to `/Volumes/New Volume/x32`, which no longer exists on this Mac (and won't exist on Linux), causing shell commands in this exact conversation ID to fail with `no such directory`.
>
> **Method A below** avoids both issues completely while keeping full continuity. **Method B** shows how to archive and load the raw session files / `agy` CLI history if you still want the full log attached on Linux.

---

## 2. Method A (Recommended) — Clean Resume in Antigravity on Linux

### Step 1: Copy Project & Handoff Files from Mac to Linux

On your Mac, copy the repo, firmware/test assets (if untracked), and this `/Users/nano/Desktop/x32` handoff folder to your Linux machine (adjust `<user>@<linux-host>`):

```sh
# 1. Code + untracked firmware/recordings (or git clone + copy untracked assets)
rsync -av --exclude='emulator/build' /Users/nano/Documents/x32/ <user>@<linux-host>:~/x32/

# 2. Handoff resume docs from Desktop
rsync -av /Users/nano/Desktop/x32/ <user>@<linux-host>:~/x32/handoff/

# 3. (Optional) Copy this conversation's transcript & brain folder for deep history lookup
rsync -av /Users/nano/.gemini/antigravity/brain/e3b6f2dd-7256-4f72-830e-e5f83a2fbe68/ \
  <user>@<linux-host>:~/x32/handoff/session-e3b6f2dd/
```

### Step 2: Open in Antigravity on Linux

- **Antigravity Desktop (2.0) / IDE:** Open the `~/x32` workspace folder (`Projects` -> select `~/x32`) and start a **New Conversation**.
- **OR Antigravity CLI (`agy`):**
  ```sh
  cd ~/x32
  agy
  ```

### Step 3: Paste This Starter Prompt

If you use **Antigravity Desktop**, you can `@`-mention `handoff/LINUX_RESUME.md` directly (or just paste the prompt below verbatim):

```text
Read handoff/LINUX_RESUME.md, SESSION_STATE.md, and emulator/EMULATION_STATUS.md carefully.
I moved the Behringer X32 emulator project from macOS to this Linux machine at ~/x32.
(If I copied the prior Mac conversation transcript, it is at handoff/session-e3b6f2dd/.system_generated/logs/transcript.jsonl for reference.)

Please do the following in order:
1. Verify our Linux build environment (cmake, clang++/g++, ninja, patched QEMU v10.0.0 built with QEMU_DIR="$HOME/qemu" sh emulator/qemu/build_qemu.sh, and x32emu built in emulator/build), then run the baseline offline + live regressions to confirm Linux parity.
2. Fix the 4 diagnosed runtime bugs detailed in handoff/LINUX_RESUME.md:
   - Bug 1: Switch mix_tx default output tap from pre-fader SP7B slot0/1 to post-fader Main L/R Master SP5B slot6/7 (+ --out-tap main|monitor) and add Master Fader attenuation testing.
   - Bug 2: Implement ADSP-21371 External Port Delay Line DMA (DMAC0/DMAC1/CPEP0/CPEP1 + P9I 0x90050) in sharc_core/sharc_jit, fix the rotated FX->Mix SPORT return mapping (FX SP3A->Mix SP3B, FX SP3B->Mix SP2A, FX SP2A->Mix SP2B), verify Mix->FX SP4A/4B -> FX SP0A/0B/1A alignment, and add an FX wet-return regression test.
   - Bug 3: Replace steady_clock-driven audio pacing with output ring watermark prefill/pacing + smooth input drift compensation in dsp_server.cpp, and add a native Linux PipeWire/PulseAudio/ALSA audio I/O backend so live mic input and speaker output work cleanly on Linux without crackling.
   - Bug 4: Test native Linux X32-Edit connection against QEMU OSC (UDP 10023) and add a host UDP OSC relay/discovery bridge rewriting /xinfo's 10.0.2.15 SLIRP IP if needed so X32-Edit discovers and connects cleanly.
```

---

## 3. Method B — Archiving & Loading the Antigravity Session Directly (`agy` / Brain Data)

### Pack the Mac Brain & Transcript Archive (Run on Mac)

```sh
tar -czf ~/Desktop/x32/antigravity_session_e3b6f2dd.tar.gz \
  -C /Users/nano/.gemini/antigravity/brain e3b6f2dd-7256-4f72-830e-e5f83a2fbe68
```

Unpack on Linux into `~/.gemini/antigravity/brain/`:

```sh
mkdir -p ~/.gemini/antigravity/brain
tar -xzf antigravity_session_e3b6f2dd.tar.gz -C ~/.gemini/antigravity/brain/
```

### Resuming Sessions in Antigravity CLI (`agy`) on Linux

In a workspace where `agy` sessions exist natively on Linux:

- **Resume the most recent session** in the current directory:
  ```sh
  cd ~/x32
  agy --continue
  # or
  agy -c
  ```
- **Resume a specific conversation ID** (once registered in that machine's session index):
  ```sh
  agy --conversation e3b6f2dd-7256-4f72-830e-e5f83a2fbe68
  ```
- **Interactive session picker inside `agy`:**
  - Run `/resume` (aliases: `/switch`, `/conversation`), then press `Ctrl+F` if needed to toggle workspace filtering.
- **Full state transfer warning:** If you want an exact 1:1 session DB mirror from macOS to Linux (`agy --conversation e3b6f2dd-7256-4f72-830e-e5f83a2fbe68` showing up in the session list), quit Antigravity/Electron completely on **both** machines before copying `~/.gemini/antigravity/` and `~/.gemini/antigravity-cli/`. Note that even then, the old conversation remains bound to `/Volumes/New Volume/x32` unless opened in a fresh Linux workspace via **Method A** above.
